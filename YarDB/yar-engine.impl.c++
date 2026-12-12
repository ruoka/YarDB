// Copyright (c) 2025-2026 Kaius Ruokonen. All rights reserved.
// SPDX-License-Identifier: MIT
// See the LICENSE file in the project root for full license text.

module yar;
import :metadata;
import std;
import xson;

namespace {

using namespace std::string_literals;

bool reopen(std::fstream& storage, const std::string& db)
{
    storage.close();
    storage.clear();
    storage.open(db, std::ios::out | std::ios::in | std::ios::binary);
    return storage.is_open();
}

// Distinguish status-restore failure from truncate/reopen failure so destroy /
// update / replace can publish the durable outcome instead of reporting failure
// while API and disk disagree.
//
// truncate_failed: resize_file failed — appends past original_size remain.
// reopen_failed: resize succeeded but the stream could not be reopened — file
// matches the pre-image size; callers must not publish successor indexes.
enum class rollback_result
{
    ok,
    status_restore_failed,
    truncate_failed,
    reopen_failed
};

rollback_result rollback(
    std::fstream& storage,
    const std::string& db,
    std::uintmax_t original_size,
    const std::vector<yar::db::position_type>& status_positions)
{
    using xson::fson::operator <<;

    // Restore prior rows to created before truncating appends. If restore fails
    // (e.g. ENOSPC) and we still truncate, reopen skips updated/deleted rows and
    // the documents disappear — silent data loss.
    storage.clear();
    auto statuses_restored = true;
    if(not status_positions.empty())
    {
        for(const auto position : status_positions)
        {
            storage.seekp(position, storage.beg);
            storage << yar::db::metadata{yar::db::metadata::created};
            if(storage.fail())
                break;
        }
        storage.flush();
        statuses_restored = not storage.fail();
    }

    if(not statuses_restored)
    {
        storage.close();
        reopen(storage, db);
        return rollback_result::status_restore_failed;
    }

    storage.close();
    auto resize_error = std::error_code{};
    std::filesystem::resize_file(db, original_size, resize_error);
    if(resize_error)
    {
        reopen(storage, db);
        return rollback_result::truncate_failed;
    }

    if(reopen(storage, db))
        return rollback_result::ok;
    return rollback_result::reopen_failed;
}

// True when every record past original_size parses completely and the file ends
// on a record boundary. Used before publishing staged indexes on truncate_failed
// so a torn ENOSPC append cannot be treated as a durable create/update/replace.
bool complete_appended_records(
    std::fstream& storage,
    const std::string& db,
    std::uintmax_t original_size,
    std::size_t expected_records)
{
    using xson::fson::operator >>;

    if(expected_records == 0)
        return false;

    auto size_error = std::error_code{};
    const auto file_size = std::filesystem::file_size(db, size_error);
    if(size_error or file_size <= original_size)
        return false;

    storage.clear();
    storage.seekg(static_cast<std::streamoff>(original_size), storage.beg);
    for(std::size_t i = 0; i < expected_records; ++i)
    {
        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        try
        {
            storage >> metadata >> document;
        }
        catch(const std::runtime_error&)
        {
            return false;
        }
        if(storage.fail())
            return false;
    }

    const auto end_pos = storage.tellg();
    if(end_pos < 0)
        return false;
    return static_cast<std::uintmax_t>(end_pos) == file_size;
}

// Best-effort: mark every complete record past original_size as updated so a
// failed multi-append that cannot be truncated does not apply a complete
// prefix on reopen. status=deleted is an appended tombstone and would erase
// the still-live prior; status=updated is skipped and leaves that prior in
// place. Stops at the first incomplete/torn tail.
void neutralize_appended_records(
    std::fstream& storage,
    const std::string& db,
    std::uintmax_t original_size)
{
    using xson::fson::operator >>;
    using xson::fson::operator <<;

    auto size_error = std::error_code{};
    const auto file_size = std::filesystem::file_size(db, size_error);
    if(size_error or file_size <= original_size)
        return;

    storage.clear();
    storage.seekg(static_cast<std::streamoff>(original_size), storage.beg);
    while(true)
    {
        const auto record_start = storage.tellg();
        if(record_start < 0)
            return;
        if(static_cast<std::uintmax_t>(record_start) >= file_size)
            break;

        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        try
        {
            storage >> metadata >> document;
        }
        catch(const std::runtime_error&)
        {
            return;
        }
        if(storage.fail())
            return;

        const auto resume = storage.tellg();
        storage.clear();
        storage.seekp(record_start, storage.beg);
        storage << yar::db::updated;
        if(storage.fail())
            return;
        storage.clear();
        storage.seekg(resume, storage.beg);
    }
    storage.flush();
}

bool is_group_marker(yar::db::metadata::action status)
{
    return status == yar::db::metadata::group_begin
        or status == yar::db::metadata::group_commit;
}

bool is_known_status(yar::db::metadata::action status)
{
    return status == yar::db::metadata::created
        or status == yar::db::metadata::updated
        or status == yar::db::metadata::deleted
        or is_group_marker(status);
}

// An appended delete record is {_id} and nothing else. A full document with
// status deleted is an in-place tombstone or a neutralized successor. Skipping
// it keeps a prior that was already loaded.
bool is_appended_delete_marker(const yar::db::object& document)
{
    if(not document.has("_id"s) or not document["_id"s].is_integer())
        return false;
    if(not document.has_objects())
        return false;
    return document.get<yar::db::object::map>().size() == 1;
}

// A delete record carries _id and no other fields. Drop that primary key.
// Secondary postings for the id are removed by finish_load().
void erase_deleted_document(yar::db::index& index, const yar::db::object& document)
{
    if(not document.has("_id"s) or not document["_id"s].is_integer())
        return;
    index.erase(document);
}

// Replay tombstones named by a durable group_commit. Idempotent: rewriting an
// already-updated or already-deleted status byte is a no-op. Runs before
// indexing so a crash between the commit record and the status bytes cannot
// resurrect a row the group deleted, and cannot leave a stale pre-image live
// beside its successor.
void finish_group_commits(std::fstream& storage, const std::string& db)
{
    using xson::fson::operator >>;
    using xson::fson::operator <<;

    struct mark
    {
        yar::db::position_type position;
        yar::db::metadata::action status;
    };

    auto size_error = std::error_code{};
    const auto file_size = std::filesystem::file_size(db, size_error);
    if(size_error)
        throw std::runtime_error{"Failed to determine database size: "s + size_error.message()};

    auto marks = std::vector<mark>{};
    storage.clear();
    storage.seekg(0, storage.beg);
    while(storage.peek() != std::char_traits<char>::eof())
    {
        const auto record_start = storage.tellg();
        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        try
        {
            storage >> metadata >> document;
        }
        catch(const std::runtime_error&)
        {
            throw std::runtime_error{
                "Corrupt database record at offset "s + std::to_string(record_start)};
        }
        if(storage.fail())
            throw std::runtime_error{
                "Failed to read database record at offset "s + std::to_string(record_start)};

        if(metadata.status != yar::db::metadata::group_commit)
            continue;

        const auto collect = [&](const std::string& field, yar::db::metadata::action status)
        {
            if(not document.has(field) or not document[field].is_array())
                return;
            for(const auto& item : document[field].get<yar::db::object::array>())
            {
                if(not item.is_integer())
                    throw std::runtime_error{
                        "Group commit lists a non-integer position at offset "s
                        + std::to_string(record_start)};
                const auto position = static_cast<yar::db::position_type>(
                    static_cast<xson::integer_type>(item));
                if(position < 0 or static_cast<std::uintmax_t>(position) >= file_size)
                    throw std::runtime_error{
                        "Group commit lists a position outside the file at offset "s
                        + std::to_string(record_start)};
                marks.push_back({position, status});
            }
        };
        collect("updated", yar::db::metadata::updated);
        collect("deleted", yar::db::metadata::deleted);
    }

    for(const auto& entry : marks)
    {
        if(storage.fail())
            break;
        storage.clear();
        storage.seekp(entry.position, storage.beg);
        storage << yar::db::metadata{entry.status};
        if(storage.fail())
            break;
    }
    storage.flush();
    if(storage.fail())
        throw std::runtime_error{"Failed to finish group commit tombstones"s};
    storage.clear();
    storage.seekg(0, storage.beg);
}

void validate_and_recover_storage(std::fstream& storage, const std::string& db)
{
    using xson::fson::operator >>;

    auto size_error = std::error_code{};
    const auto file_size = std::filesystem::file_size(db, size_error);
    if(size_error)
        throw std::runtime_error{"Failed to determine database size: "s + size_error.message()};

    auto last_complete = std::streamoff{0};
    auto open_group = std::optional<std::streamoff>{};
    storage.clear();
    storage.seekg(0, storage.beg);

    while(static_cast<std::uintmax_t>(last_complete) < file_size)
    {
        const auto record_start = last_complete;
        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        try
        {
            storage >> metadata >> document;
        }
        catch(const std::runtime_error&)
        {
            if(not storage.eof())
                throw std::runtime_error{
                    "Corrupt database record at offset "s + std::to_string(record_start)};
        }

        if(storage.fail())
        {
            if(not storage.eof())
                throw std::runtime_error{
                    "Failed to read database record at offset "s + std::to_string(record_start)};
            break;
        }

        if(not is_known_status(metadata.status))
            throw std::runtime_error{
                "Invalid database record status at offset "s + std::to_string(record_start)};

        if(metadata.position != record_start)
            throw std::runtime_error{
                "Invalid database record position at offset "s + std::to_string(record_start)};

        if(metadata.previous >= metadata.position or metadata.previous < -1)
            throw std::runtime_error{
                "Invalid database history link at offset "s + std::to_string(record_start)};

        if(metadata.status == yar::db::metadata::group_begin)
        {
            if(not open_group.has_value())
                open_group = record_start;
        }
        else if(metadata.status == yar::db::metadata::group_commit)
        {
            if(not open_group.has_value())
                throw std::runtime_error{
                    "Group commit without a begin record at offset "s
                    + std::to_string(record_start)};
            open_group.reset();
        }

        last_complete = storage.tellg();
        if(last_complete <= record_start)
            throw std::runtime_error{
                "Database scan made no progress at offset "s + std::to_string(record_start)};
    }

    // An open group has no commit record. Drop it entirely, including complete
    // document records inside it. A torn tail that is not inside a group still
    // trims back to the last complete record.
    const auto recover_to = open_group.value_or(last_complete);
    if(static_cast<std::uintmax_t>(recover_to) == file_size)
    {
        storage.clear();
        return;
    }

    storage.close();
    auto resize_error = std::error_code{};
    std::filesystem::resize_file(db, static_cast<std::uintmax_t>(recover_to), resize_error);
    if(resize_error or not reopen(storage, db))
        throw std::runtime_error{
            "Failed to recover truncated database tail at offset "s + std::to_string(recover_to)};
}

template<typename T, typename Extractor>
auto metadata_value(
    std::istream& storage,
    const yar::db::index_view& view,
    const yar::db::object& selector,
    Extractor extractor)
{
    using xson::fson::operator >>;

    for(const auto position : view)
    {
        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        storage.clear();
        storage.seekg(position, storage.beg);
        storage >> metadata >> document;
        if(document.match(selector))
            return std::optional<T>{extractor(metadata)};
    }

    return std::optional<T>{};
}

void assign_revision(yar::db::document_revision* revision, const yar::db::metadata& metadata_record)
{
    if(revision == nullptr)
        return;
    revision->position = metadata_record.position;
    revision->timestamp = metadata_record.timestamp;
}

const yar::db::index* find_index(
    const std::map<std::string, yar::db::index>& indexes,
    std::string_view collection)
{
    const auto it = indexes.find(std::string{collection});
    if(it == indexes.end())
        return nullptr;
    return std::addressof(it->second);
}

yar::db::index* find_index(
    std::map<std::string, yar::db::index>& indexes,
    std::string_view collection)
{
    const auto it = indexes.find(std::string{collection});
    if(it == indexes.end())
        return nullptr;
    return std::addressof(it->second);
}

// Crash between appending a successor and tombstoning the prior row can leave
// two status=created records for one _id. The later one is the live version:
// index::finish_load() keeps its postings, and the earlier row is marked
// updated on disk before the later one is loaded.
void heal_prior_live_row(
    std::fstream& storage,
    const yar::db::index& index,
    const yar::db::object& document)
{
    using xson::fson::operator >>;
    using xson::fson::operator <<;

    if(not document.has("_id"s) or not document["_id"s].is_integer())
        return;

    const auto id = static_cast<yar::db::sequence_type>(document["_id"s]);
    const auto prior_position = index.position(id);
    if(not prior_position.has_value())
        return;

    const auto resume = storage.tellg();
    auto prior_metadata = yar::db::metadata{};
    auto prior_document = yar::db::object{};
    storage.clear();
    storage.seekg(*prior_position, storage.beg);
    storage >> prior_metadata >> prior_document;
    if(not storage.fail() and prior_metadata.status == yar::db::metadata::created)
    {
        storage.clear();
        storage.seekp(*prior_position, storage.beg);
        storage << yar::db::updated;
        storage.flush();
    }

    storage.clear();
    storage.seekg(resume, storage.beg);
}

yar::db::db_error unique_error(
    yar::db::db_operation operation,
    const yar::db::unique_conflict& clash,
    bool duplicates)
{
    auto message = ""s;
    if(not clash.primitive)
        message = "Unique field "s + clash.field + " must be a primitive"s;
    else if(duplicates)
        message = "Unique field "s + clash.field + " already has duplicate values"s;
    else
        message = "Unique value for "s + clash.field + " already exists"s;

    auto error = yar::db::db_error{yar::db::db_error_code::conflict, operation, std::move(message)};
    if(clash.id.has_value())
        error.conflict_id = static_cast<std::int64_t>(*clash.id);
    return error;
}

// Mutates the live index under the caller's exclusive lock. commit() keeps the
// edits; otherwise the destructor puts the maps back. A collection this object
// created is removed, which drops its edits without copying a map.
class write_undo
{
public:

    explicit write_undo(std::map<std::string, yar::db::index>& indexes) :
        m_indexes{indexes}
    {}

    write_undo(const write_undo&) = delete;

    write_undo& operator=(const write_undo&) = delete;

    ~write_undo()
    {
        rollback();
    }

    yar::db::index& operator[](std::string_view collection)
    {
        auto name = std::string{collection};
        auto it = m_indexes.find(name);
        if(it == m_indexes.end())
        {
            it = m_indexes.emplace(name, yar::db::index{}).first;
            m_created.push_back(it->first);
        }
        return it->second;
    }

    yar::db::index_undo* log(std::string_view collection)
    {
        auto it = m_edits.try_emplace(std::string{collection}).first;
        return std::addressof(it->second);
    }

    void commit() noexcept
    {
        if(not m_active)
            return;
        m_active = false;
        m_edits.clear();
        m_created.clear();
    }

private:

    void rollback()
    {
        if(not std::exchange(m_active, false))
            return;

        for(const auto& name : m_created)
            m_edits.erase(name);

        for(auto& [name, edits] : m_edits)
        {
            if(const auto it = m_indexes.find(name); it != m_indexes.end())
                edits.apply(it->second);
        }
        m_edits.clear();

        for(const auto& name : m_created)
            m_indexes.erase(name);
        m_created.clear();
    }

    std::map<std::string, yar::db::index>& m_indexes;
    std::map<std::string, yar::db::index_undo> m_edits;
    std::vector<std::string> m_created;
    bool m_active = true;
};

} // namespace

yar::db::engine::engine(std::string_view db) :
    m_db{db},
    m_lock{m_db},
    m_index{},
    m_storage{}
{
    m_storage.open(m_db, std::ios::out | std::ios::in | std::ios::binary);
    if(not m_storage.is_open())
        m_storage.open(m_db, std::ios::out | std::ios::in | std::ios::binary | std::ios::trunc);
    if(not m_storage.is_open())
        throw std::runtime_error{"Failed to open/create DB "s + m_db};
    validate_and_recover_storage(m_storage, m_db);
    finish_group_commits(m_storage, m_db);
    setup_index_structure();
    populate_indexes();
}

yar::db::engine::engine(yar::db::engine&& e) :
    m_db{std::move(e.m_db)},
    m_lock{std::move(e.m_lock)},
    m_index{std::move(e.m_index)},
    m_storage{std::move(e.m_storage)},
    m_writable{std::exchange(e.m_writable, false)}
{}

yar::db::engine::~engine() = default;

std::ifstream yar::db::engine::open_reader() const
{
    auto reader = std::ifstream{m_db, std::ios::in | std::ios::binary};
    if(not reader.is_open())
        throw std::runtime_error{"Failed to open database for reading: "s + m_db};
    return reader;
}

bool yar::db::engine::preconditions_met(
    const metadata& metadata_record,
    const write_preconditions& preconditions) const
{
    if(preconditions.if_match_position
        and metadata_record.position != *preconditions.if_match_position)
        return false;

    if(preconditions.if_unmodified_since)
    {
        using namespace std::chrono;
        const auto document_seconds = floor<seconds>(metadata_record.timestamp);
        const auto client_seconds = floor<seconds>(*preconditions.if_unmodified_since);
        if(document_seconds > client_seconds)
            return false;
    }

    return true;
}

void yar::db::engine::setup_index_structure()
{
    using xson::fson::operator >>;

    m_storage.clear();
    m_storage.seekg(0, m_storage.beg);

    // Empty files: do not invoke FSON decode (empty input is an error).
    while(m_storage.peek() != std::char_traits<char>::eof())
    {
        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        m_storage >> metadata >> document;

        if(m_storage.fail())
            break;

        if(is_group_marker(metadata.status))
            continue;

        m_index[metadata.collection].update(document);

        if(metadata.collection == "_db"s)
        {
            const auto collection_name = static_cast<std::string>(document["collection"s]);
            auto keys = document["keys"s];
            auto temp = std::vector<std::string>{};
            for(const auto& k : keys.get<yar::db::object::array>())
                temp.push_back(k);

            m_index[collection_name].add(temp);
            if(document.has("unique"s) and document["unique"s].is_array())
            {
                auto unique_names = std::vector<std::string>{};
                for(const auto& field : document["unique"s].get<yar::db::object::array>())
                {
                    if(field.is_string())
                        unique_names.push_back(static_cast<std::string>(field));
                }
                m_index[collection_name].add_unique(unique_names);
            }
        }
    }
}

void yar::db::engine::populate_indexes()
{
    using xson::fson::operator >>;

    m_storage.clear();
    m_storage.seekg(0, m_storage.beg);

    // Empty files: do not invoke FSON decode (empty input is an error).
    while(m_storage.peek() != std::char_traits<char>::eof())
    {
        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        m_storage >> metadata >> document;

        if(m_storage.fail())
            break;

        if(is_group_marker(metadata.status))
            continue;

        // An appended delete record names the _id and does not rewrite the
        // earlier document. Hide that id. A full document with status deleted
        // is an in-place tombstone or a neutralized successor: skip it so a
        // prior created row stays live.
        if(metadata.status == metadata::deleted)
        {
            if(is_appended_delete_marker(document))
                erase_deleted_document(m_index[metadata.collection], document);
            continue;
        }

        if(metadata.status == metadata::updated)
            continue;

        auto& index = m_index[metadata.collection];
        heal_prior_live_row(m_storage, index, document);
        index.load(document, metadata.position);
    }
    for(auto& index : m_index | std::views::values)
        index.finish_load();
}

yar::db::db_result<> yar::db::engine::reindex()
{
    using xson::fson::operator >>;

    auto lock = std::unique_lock{m_rwlock};

    if(not m_writable)
        return std::unexpected{db_error(
            db_error_code::rollback_failure,
            db_operation::reindex,
            "Database writes are disabled after an unsuccessful rollback"s)};

    auto rebuilt = decltype(m_index){};
    for(const auto& [collection, current] : m_index)
    {
        auto& rebuilt_index = rebuilt[collection];
        rebuilt_index.add(current.keys());
        rebuilt_index.add_unique(current.unique_keys());
    }

    m_storage.clear();
    m_storage.seekg(0, m_storage.beg);
    while(m_storage.peek() != std::char_traits<char>::eof())
    {
        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        m_storage >> metadata >> document;
        if(m_storage.fail())
        {
            m_storage.clear();
            return std::unexpected{db_error(
                db_error_code::corrupt_storage,
                db_operation::reindex,
                "Failed to read a stored document while rebuilding indexes"s)};
        }

        if(is_group_marker(metadata.status))
            continue;

        auto& rebuilt_index = rebuilt[metadata.collection];
        rebuilt_index.update(document);
        if(metadata.status == metadata::deleted)
        {
            if(is_appended_delete_marker(document))
                erase_deleted_document(rebuilt_index, document);
            continue;
        }
        // Rebuilds must not mutate durable statuses; reopen already heals
        // dual-live rows. finish_load() keeps the later version in memory.
        if(metadata.status != metadata::updated)
            rebuilt_index.load(document, metadata.position);
    }
    m_storage.clear();
    for(auto& rebuilt_index : rebuilt | std::views::values)
        rebuilt_index.finish_load();
    m_index = std::move(rebuilt);
    return {};
}

std::vector<std::string> yar::db::engine::indexed_keys(std::string_view collection) const
{
    auto lock = std::shared_lock{m_rwlock};
    const auto* index = find_index(m_index, collection);
    if(index == nullptr)
        return {};
    return index->keys() | std::ranges::to<std::vector<std::string>>();
}

std::vector<std::string> yar::db::engine::unique_keys(std::string_view collection) const
{
    auto lock = std::shared_lock{m_rwlock};
    const auto* index = find_index(m_index, collection);
    if(index == nullptr)
        return {};
    return index->unique_keys() | std::ranges::to<std::vector<std::string>>();
}

yar::db::db_result<> yar::db::engine::index(
    std::string_view collection,
    std::vector<std::string> keys,
    std::vector<std::string> unique)
{
    using xson::fson::operator >>;

    auto lock = std::unique_lock{m_rwlock};

    if(not m_writable)
        return std::unexpected{db_error(
            db_error_code::rollback_failure,
            db_operation::index,
            "Database writes are disabled after an unsuccessful rollback"s)};

    auto undo = write_undo{m_index};
    auto& current_index = undo[collection];
    auto* log = undo.log(collection);
    current_index.add(keys, log);
    for(const auto& field : unique)
    {
        if(not std::ranges::contains(current_index.keys(), field))
            return std::unexpected{db_error(
                db_error_code::conflict,
                db_operation::index,
                "Unique field "s + field + " is not an index key"s)};
    }
    current_index.add_unique(unique, log);

    // Populate new secondaries from live primary rows before unlock. add()
    // creates empty maps; view() then treats the field as indexed and returns
    // no positions — false-empty $filter/read results until a later reindex().
    // HTTP PUT/PATCH /_db and yarimport call reindex() separately, so the gap
    // is visible to concurrent readers (and sticky if that reindex fails).
    auto positions = std::vector<position_type>{};
    for(const auto position : current_index.view(object{}))
        positions.push_back(position);

    auto reader = open_reader();
    for(const auto position : positions)
    {
        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        reader.clear();
        reader.seekg(position, reader.beg);
        reader >> metadata >> document;
        if(reader.fail())
            return std::unexpected{db_error(
                db_error_code::corrupt_storage,
                db_operation::index,
                "Failed to read a live document while populating secondary indexes"s)};
        if(const auto clash = current_index.non_primitive_unique(document))
            return std::unexpected{unique_error(db_operation::index, *clash, false)};
        current_index.insert(document, position, log);
    }

    if(const auto clash = current_index.duplicate_unique())
        return std::unexpected{unique_error(db_operation::index, *clash, true)};

    auto selector = yar::db::object{"collection"s, std::string{collection}};
    auto document = yar::db::object{selector, {"keys"s, current_index.keys()}};
    if(not current_index.unique_keys().empty())
    {
        auto unique_values = yar::db::object{yar::db::object::array{}};
        for(const auto& name : current_index.unique_keys())
            unique_values += yar::db::object{name};
        document["unique"s] = std::move(unique_values);
    }
    auto documents = yar::db::object{};
    auto result = upsert_impl("_db"s, selector, document, documents);
    if(not result)
        return std::unexpected{db_error(
            result.error().code,
            db_operation::index,
            result.error().message)};
    undo.commit();
    return {};
}

yar::db::db_result<> yar::db::engine::create(
    std::string_view collection,
    yar::db::object& document,
    yar::db::document_revision* revision)
{
    auto lock = std::unique_lock{m_rwlock};
    return create_impl(collection, document, revision);
}

yar::db::db_result<> yar::db::engine::create_impl(
    std::string_view collection,
    yar::db::object& document,
    yar::db::document_revision* revision)
{
    using xson::fson::operator <<;

    if(revision != nullptr)
        *revision = {};

    if(not m_writable)
        return std::unexpected{db_error(
            db_error_code::rollback_failure,
            db_operation::create,
            "Database writes are disabled after an unsuccessful rollback"s)};

    auto file_size_error = std::error_code{};
    const auto original_size = std::filesystem::file_size(m_db, file_size_error);
    if(file_size_error)
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::create,
            "Failed to determine database size: "s + file_size_error.message())};

    auto undo = write_undo{m_index};
    auto& index = undo[collection];
    auto* log = undo.log(collection);

    // Client-/import-supplied _id must not clobber an existing primary key.
    // index::insert overwrites m_primary_keys[id], which orphans the prior
    // live record and can leave secondary indexes pointing at the old position.
    if(document.has("_id"s))
    {
        if(not document["_id"s].is_integer())
            return std::unexpected{db_error(
                db_error_code::conflict,
                db_operation::create,
                "Document _id must be an integer"s)};

        const auto id = static_cast<yar::db::sequence_type>(document["_id"s]);
        if(index.contains_id(id))
            return std::unexpected{db_error(
                db_error_code::conflict,
                db_operation::create,
                "Document with _id "s + std::to_string(id) + " already exists"s)};
    }

    if(const auto clash = index.conflicts_with(document))
        return std::unexpected{unique_error(db_operation::create, *clash, false)};

    auto metadata = yar::db::metadata{std::string{collection}};
    m_storage.clear();
    m_storage.seekp(0, m_storage.end);
    index.update(document, log);
    m_storage << metadata << document;
    m_storage.flush();
    if(m_storage.fail())
    {
        const auto rolled_back = rollback(
            m_storage,
            m_db,
            original_size,
            {});
        // Durable complete append remains when truncate fails. Keep the index
        // edits so the live map matches reopen. A torn append must not — reopen
        // would drop the incomplete tail while we would have tombstoned nothing
        // here, but update/replace siblings of this path would lose priors.
        if(rolled_back == rollback_result::truncate_failed)
        {
            if(complete_appended_records(m_storage, m_db, original_size, 1))
            {
                index.insert(document, metadata.position, log);
                undo.commit();
                assign_revision(revision, metadata);
                return {};
            }
            // Incomplete tail cannot publish. Neutralize any complete prefix so
            // reopen does not apply a partial durable create after failure.
            neutralize_appended_records(m_storage, m_db, original_size);
            m_writable = false;
            return std::unexpected{db_error(
                db_error_code::rollback_failure,
                db_operation::create,
                "Create append was incomplete and could not be rolled back"s)};
        }
        if(rolled_back != rollback_result::ok)
        {
            m_writable = false;
            return std::unexpected{db_error(
                db_error_code::rollback_failure,
                db_operation::create,
                "Create failed and the appended record could not be rolled back"s)};
        }
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::create,
            "Failed to append and flush the new document"s)};
    }

    index.insert(document, metadata.position, log);
    undo.commit();
    assign_revision(revision, metadata);
    return {};
}

std::size_t yar::db::engine::count(std::string_view collection, const yar::db::object& selector) const
{
    auto lock = std::shared_lock{m_rwlock};
    const auto* index = find_index(m_index, collection);
    if(index == nullptr)
        return 0;

    auto reader = open_reader();
    return index->count(reader, selector);
}

namespace {

struct sort_value
{
    bool present = false;
    xson::primitive value{};
};

auto sort_value_of(const yar::db::object& value)
{
    if(not value.has_value() or value.is_null())
        return sort_value{};
    return sort_value{true, value.get<xson::primitive>()};
}

auto sort_field(const yar::db::object& document, const std::string& field)
{
    if(not document.has(field))
        return sort_value{};
    return sort_value_of(document[field]);
}

auto id_of(const yar::db::object& document)
{
    if(document.has("_id"s) and document["_id"s].is_integer())
        return static_cast<std::int64_t>(document["_id"s]);
    return std::int64_t{0};
}

// nullopt when this key does not order the two sides.
std::optional<bool> field_before(const sort_value& left, const sort_value& right, bool descending)
{
    if(left.present != right.present)
        return left.present and not right.present;
    if(not left.present)
        return std::nullopt;
    if(xson::primitive_equal(left.value, right.value))
        return std::nullopt;
    const auto less = xson::primitive_less(left.value, right.value);
    return descending ? not less : less;
}

bool document_before(
    const yar::db::object& lhs,
    const yar::db::object& rhs,
    std::span<const yar::db::orderby_key> keys)
{
    for(const auto& key : keys)
    {
        if(const auto cmp = field_before(
            sort_field(lhs, key.field),
            sort_field(rhs, key.field),
            key.descending))
            return *cmp;
    }
    return id_of(lhs) < id_of(rhs);
}

void erase_selector_key(yar::db::object& selector, const std::string& key)
{
    if(selector.has_objects())
        selector.get<yar::db::object::map>().erase(key);
}

// Primary-key resume. The next walk starts after cursor, so that row and every
// row on the already-returned side are not read. $desc reverses the walk.
void resume_primary_key(yar::db::object& query, xson::integer_type cursor)
{
    const auto descending = query.has("$desc"s);
    const auto excluded = [&](xson::integer_type id)
    {
        return descending ? id >= cursor : id <= cursor;
    };
    const auto reject = [&]
    {
        auto bound = yar::db::object{};
        bound["$gt"s] = xson::integer_type{0};
        bound["$lt"s] = xson::integer_type{0};
        query["_id"s] = std::move(bound);
    };

    if(not query.has("_id"s))
    {
        auto bound = yar::db::object{};
        if(descending)
        {
            bound["$lt"s] = cursor;
            bound["$desc"s] = true;
        }
        else
            bound["$gt"s] = cursor;
        query["_id"s] = std::move(bound);
        return;
    }

    auto id_sel = query["_id"s];
    if(id_sel.has_value())
    {
        // A double, null, or string is not a map key. Replacing it with an
        // empty span drops the row: `_id eq 2.0` matches id 2, and an or-filter
        // page whose cursor is an earlier id must still return it. match()
        // applies the comparison. The read loop skips ids already returned.
        if(not id_sel.is_integer())
            return;
        if(excluded(static_cast<xson::integer_type>(id_sel)))
            reject();
        return;
    }
    if(not id_sel.has_objects())
    {
        reject();
        return;
    }
    if(id_sel.has("$eq"s))
    {
        const auto& exact = id_sel["$eq"s];
        if(not exact.is_integer())
            return;
        if(excluded(static_cast<xson::integer_type>(exact)))
            reject();
        return;
    }

    if(descending)
    {
        if(id_sel.has("$lt"s))
        {
            if(id_sel["$lt"s].is_integer()
                and static_cast<xson::integer_type>(id_sel["$lt"s]) > cursor)
                id_sel["$lt"s] = cursor;
        }
        else if(id_sel.has("$lte"s))
        {
            if(id_sel["$lte"s].is_integer()
                and static_cast<xson::integer_type>(id_sel["$lte"s]) >= cursor)
            {
                id_sel.get<yar::db::object::map>().erase("$lte"s);
                id_sel["$lt"s] = cursor;
            }
        }
        else
            id_sel["$lt"s] = cursor;
        id_sel["$desc"s] = true;
    }
    else if(id_sel.has("$gt"s))
    {
        if(id_sel["$gt"s].is_integer()
            and static_cast<xson::integer_type>(id_sel["$gt"s]) < cursor)
            id_sel["$gt"s] = cursor;
    }
    else if(id_sel.has("$gte"s))
    {
        if(id_sel["$gte"s].is_integer()
            and static_cast<xson::integer_type>(id_sel["$gte"s]) <= cursor)
        {
            id_sel.get<yar::db::object::map>().erase("$gte"s);
            id_sel["$gt"s] = cursor;
        }
    }
    else
        id_sel["$gt"s] = cursor;

    query["_id"s] = std::move(id_sel);
}

} // namespace

std::vector<yar::db::orderby_key> yar::db::orderby_keys(const yar::db::object& selector)
{
    if(not selector.has("$orderby"s))
        return {};

    const auto& value = selector["$orderby"s];
    if(value.is_string())
    {
        return {yar::db::orderby_key{
            static_cast<std::string>(value),
            selector.has("$desc"s)}};
    }

    if(not value.is_array())
        return {};

    auto keys = std::vector<yar::db::orderby_key>{};
    for(const auto& item : value.get<yar::db::object::array>())
    {
        if(not item.is_object() or not item.has("field"s) or not item["field"s].is_string())
            continue;
        auto key = yar::db::orderby_key{};
        key.field = static_cast<std::string>(item["field"s]);
        key.descending = item.has("descending"s)
            and item["descending"s].is_boolean()
            and static_cast<bool>(item["descending"s]);
        keys.push_back(std::move(key));
    }
    return keys;
}

void yar::db::apply_orderby(yar::db::object& documents, std::span<const yar::db::orderby_key> keys)
{
    if(not documents.is_array() or keys.empty())
        return;

    auto& items = documents.get<yar::db::object::array>();
    std::ranges::sort(items, [&](const yar::db::object& lhs, const yar::db::object& rhs)
    {
        return document_before(lhs, rhs, keys);
    });
}

bool yar::db::after_orderby_keyset(
    const yar::db::object& document,
    std::span<const yar::db::orderby_key> keys,
    const yar::db::object& values)
{
    if(keys.empty() or not values.is_array())
        return false;

    const auto& entries = values.get<yar::db::object::array>();
    if(entries.size() != keys.size() + 1 or not entries.back().is_integer())
        return false;

    const auto left_id = static_cast<std::int64_t>(entries.back());
    for(auto i = std::size_t{0}; i < keys.size(); ++i)
    {
        if(const auto cmp = field_before(
            sort_value_of(entries[i]),
            sort_field(document, keys[i].field),
            keys[i].descending))
            return *cmp;
    }
    return left_id < id_of(document);
}

void yar::db::apply_orderby(yar::db::object& documents, std::string_view field, bool descending)
{
    const auto key = yar::db::orderby_key{std::string{field}, descending};
    apply_orderby(documents, std::span{&key, 1});
}

bool yar::db::engine::read(
    std::string_view collection,
    const yar::db::object& selector,
    yar::db::object& documents)
{
    auto unused = document_revision{};
    return read(collection, selector, documents, unused);
}

bool yar::db::engine::read(
    std::string_view collection,
    const yar::db::object& selector,
    yar::db::object& documents,
    yar::db::document_revision& revision)
{
    using xson::fson::operator >>;

    revision = {};
    auto lock = std::shared_lock{m_rwlock};
    // Always leave documents as an array so missing collections match the
    // empty-collection contract (HTTP entity sets stringify as []).
    documents = yar::db::object{yar::db::object::array{}};
    const auto* index = find_index(m_index, collection);
    if(index == nullptr)
        return false;
    auto top = std::numeric_limits<yar::db::sequence_type>::max();
    if(selector.has("$top"s))
        top = selector["$top"s];

    auto skip = sequence_type{0};
    if(selector.has("$skip"s))
        skip = selector["$skip"s];

    // $after_id resumes a primary-key walk after that _id. $after resumes an
    // $orderby walk after that tuple. Both are removed before match(); $after
    // rows may still be read, and they are not copied into the result.
    auto query = selector;
    auto after_values = std::optional<yar::db::object>{};
    if(query.has("$after"s))
    {
        if(query["$after"s].is_array())
            after_values = query["$after"s];
        erase_selector_key(query, "$after"s);
    }
    auto after_id = std::optional<xson::integer_type>{};
    if(query.has("$after_id"s))
    {
        if(query["$after_id"s].is_integer())
            after_id = static_cast<xson::integer_type>(query["$after_id"s]);
        erase_selector_key(query, "$after_id"s);
    }
    // match() compares an unknown $-key as a field, so $etag leaves the query too.
    const auto stamp = query.has("$etag"s);
    erase_selector_key(query, "$etag"s);

    // $orderby of _id alone is the index walk, which $desc reverses. Its
    // $skiptoken keyset ends with that _id, so it resumes the walk there.
    const auto keys = orderby_keys(query);
    const auto primary_id_order = keys.size() == 1 and keys.front().field == "_id"s;
    const auto orderby = not keys.empty() and not primary_id_order;
    if(primary_id_order)
    {
        if(keys.front().descending)
            query["$desc"s] = true;
        else
            erase_selector_key(query, "$desc"s);

        if(after_values and not after_id)
        {
            const auto& keyset = after_values->get<object::array>();
            if(not keyset.empty() and keyset.back().is_integer())
                after_id = static_cast<xson::integer_type>(keyset.back());
        }
    }
    if(not orderby and after_id)
        resume_primary_key(query, *after_id);

    auto success = false;
    auto reader = open_reader();

    for(const auto position : index->view(query))
    {
        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        reader.clear();
        reader.seekg(position, reader.beg);
        reader >> metadata >> document;
        if(document.match(query))
        {
            if(stamp)
                document["@odata.etag"s] = entity_tag(metadata.position);
            if(not orderby or primary_id_order)
            {
                // resume_primary_key moves an integer _id bound past the cursor.
                // A double, null, or string bound is left unchanged, and the
                // primary span is then every live id. Rows on the already
                // returned side would repeat, so the next page never advances.
                if(after_id)
                {
                    const auto id = id_of(document);
                    const auto cursor = static_cast<std::int64_t>(*after_id);
                    const auto already_returned = query.has("$desc"s)
                        ? id >= cursor
                        : id <= cursor;
                    if(already_returned)
                        continue;
                }

                if(skip > 0)
                {
                    --skip;
                    continue;
                }

                // $top=0 must yield an empty page. Post-decrement (`--top == 0`)
                // never stops when top starts at 0 (underflow), and would return
                // every match instead.
                if(top == 0)
                    break;

                // Capture under this shared lock so body and ETag/Last-Modified
                // cannot come from different live versions.
                if(not revision.position.has_value())
                    assign_revision(&revision, metadata);

                documents += std::move(document);
                success = true;
                --top;
                continue;
            }

            if(after_values and not after_orderby_keyset(document, keys, *after_values))
                continue;

            documents += std::move(document);
            success = true;
        }
    }

    if(orderby and success)
    {
        apply_orderby(documents, keys);

        auto& items = documents.get<yar::db::object::array>();
        if(skip > 0)
        {
            if(static_cast<std::size_t>(skip) >= items.size())
            {
                documents = yar::db::object{yar::db::object::array{}};
                return false;
            }
            items.erase(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(skip));
        }
        if(top < std::numeric_limits<yar::db::sequence_type>::max()
            and static_cast<std::size_t>(top) < items.size())
        {
            items.resize(static_cast<std::size_t>(top));
        }
        success = not items.empty();
    }

    return success;
}

std::optional<std::chrono::system_clock::time_point> yar::db::engine::metadata_timestamp(
    std::string_view collection,
    const yar::db::object& selector) const
{
    auto lock = std::shared_lock{m_rwlock};
    const auto* index = find_index(m_index, collection);
    if(index == nullptr)
        return std::nullopt;

    auto reader = open_reader();
    return metadata_value<std::chrono::system_clock::time_point>(
        reader, index->view(selector), selector, [](const yar::db::metadata& m) { return m.timestamp; });
}

std::optional<std::int64_t> yar::db::engine::metadata_position(
    std::string_view collection,
    const yar::db::object& selector) const
{
    auto lock = std::shared_lock{m_rwlock};
    const auto* index = find_index(m_index, collection);
    if(index == nullptr)
        return std::nullopt;

    auto reader = open_reader();
    return metadata_value<std::int64_t>(
        reader, index->view(selector), selector, [](const yar::db::metadata& m) { return m.position; });
}

yar::db::db_result<std::size_t> yar::db::engine::update(
    std::string_view collection,
    const yar::db::object& selector,
    const yar::db::object& updates,
    yar::db::object& documents,
    write_preconditions preconditions,
    yar::db::document_revision* revision)
{
    auto lock = std::unique_lock{m_rwlock};
    return update_impl(collection, selector, updates, documents, preconditions, revision);
}

yar::db::db_result<std::size_t> yar::db::engine::update_impl(
    std::string_view collection,
    const yar::db::object& selector,
    const yar::db::object& updates,
    yar::db::object& documents,
    write_preconditions preconditions,
    yar::db::document_revision* revision)
{
    using xson::fson::operator >>;
    using xson::fson::operator <<;

    if(revision != nullptr)
        *revision = {};

    if(not m_writable)
        return std::unexpected{db_error(
            db_error_code::rollback_failure,
            db_operation::update,
            "Database writes are disabled after an unsuccessful rollback"s)};

    documents = yar::db::object{yar::db::object::array{}};
    struct pending_update
    {
        position_type position;
        metadata metadata_record;
        object old_document;
        object new_document;
    };
    auto pending = std::vector<pending_update>{};
    const auto* index = find_index(m_index, collection);
    if(index == nullptr)
        return 0;

    for(const auto position : index->view(selector))
    {
        auto metadata = yar::db::metadata{};
        auto old_document = yar::db::object{};
        m_storage.clear();
        m_storage.seekg(position, m_storage.beg);
        m_storage >> metadata >> old_document;
        if(m_storage.fail())
            return std::unexpected{db_error(
                db_error_code::corrupt_storage,
                db_operation::update,
                "Failed to read a document selected for update"s)};
        if(old_document.match(selector))
        {
            if(not preconditions_met(metadata, preconditions))
                return std::unexpected{db_error(
                    db_error_code::precondition_failed,
                    db_operation::update,
                    "Write preconditions were not met"s)};

            auto new_document = old_document;
            new_document += updates;
            if(new_document.has("_id"s))
            {
                if(not new_document["_id"s].is_integer())
                    return std::unexpected{db_error(
                        db_error_code::conflict,
                        db_operation::update,
                        "Document _id must be an integer"s)};

                const auto new_id = static_cast<sequence_type>(new_document["_id"s]);
                const auto old_id = static_cast<sequence_type>(old_document["_id"s]);
                if(new_id != old_id)
                    return std::unexpected{db_error(
                        db_error_code::conflict,
                        db_operation::update,
                        "Document _id is immutable"s)};
            }
            pending.push_back({position, metadata, std::move(old_document), std::move(new_document)});
        }
    }

    if(pending.empty())
        return 0;

    {
        auto rehearsal = write_undo{m_index};
        auto& checking_index = rehearsal[collection];
        auto* log = rehearsal.log(collection);
        for(auto& entry : pending)
        {
            if(const auto clash = checking_index.conflicts_with(entry.new_document))
                return std::unexpected{unique_error(db_operation::update, *clash, false)};
            checking_index.replace(entry.old_document, entry.new_document, entry.position, log);
        }
    }

    auto file_size_error = std::error_code{};
    const auto original_size = std::filesystem::file_size(m_db, file_size_error);
    if(file_size_error)
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::update,
            "Failed to determine database size: "s + file_size_error.message())};

    auto undo = write_undo{m_index};
    auto& staged_index = undo[collection];
    auto* log = undo.log(collection);
    for(auto& entry : pending)
    {
        // Do not clear() away a prior append failure. ENOSPC mid-batch can leave
        // a torn record; clearing failbit and appending further successors would
        // let the status phase tombstone every prior while reopen truncates at
        // the tear and drops the later successors — silent data loss.
        if(m_storage.fail())
            break;

        staged_index.update(entry.new_document, log);
        m_storage.clear();
        m_storage.seekp(0, m_storage.end);
        m_storage << entry.metadata_record << entry.new_document;
        if(m_storage.fail())
            break;

        staged_index.replace(entry.old_document, entry.new_document, entry.metadata_record.position, log);
    }
    m_storage.flush();
    if(m_storage.fail())
    {
        const auto rolled_back = rollback(
            m_storage,
            m_db,
            original_size,
            {});
        // Complete successors remain on disk. Without publishing staged, live
        // reads keep the pre-image while reopen supersedes to the new version.
        // Incomplete (torn) appends must not tombstone priors — reopen drops the
        // torn tail and would otherwise lose the documents.
        if(rolled_back == rollback_result::truncate_failed)
        {
            if(complete_appended_records(m_storage, m_db, original_size, pending.size()))
            {
                for(const auto& entry : pending)
                {
                    if(m_storage.fail())
                        break;

                    m_storage.clear();
                    m_storage.seekp(entry.position, m_storage.beg);
                    m_storage << yar::db::updated;
                    if(m_storage.fail())
                        break;
                }
                m_storage.flush();
                for(auto& entry : pending)
                    documents += std::move(entry.new_document);
                undo.commit();
                assign_revision(revision, pending.front().metadata_record);
                return pending.size();
            }
            // N-1 complete + torn last: mark the complete prefix updated so
            // reopen skips those successors and keeps every prior. Stamping
            // deleted would erase those ids.
            neutralize_appended_records(m_storage, m_db, original_size);
            m_writable = false;
            return std::unexpected{db_error(
                db_error_code::rollback_failure,
                db_operation::update,
                "Update append was incomplete and could not be rolled back"s)};
        }
        if(rolled_back != rollback_result::ok)
        {
            m_writable = false;
            return std::unexpected{db_error(
                db_error_code::rollback_failure,
                db_operation::update,
                "Update append failed and could not be rolled back"s)};
        }
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::update,
            "Failed to append and flush updated documents"s)};
    }

    auto status_positions = std::vector<position_type>{};
    status_positions.reserve(pending.size());
    // Do not clear() away a mid-loop tombstone failure (same discipline as the
    // append loop above). A masked failure would let flush succeed and publish
    // while some priors remain status=created beside durable successors.
    for(const auto& entry : pending)
    {
        if(m_storage.fail())
            break;

        m_storage.clear();
        m_storage.seekp(entry.position, m_storage.beg);
        m_storage << yar::db::updated;
        if(m_storage.fail())
            break;

        status_positions.push_back(entry.position);
    }
    m_storage.flush();
    if(m_storage.fail())
    {
        // Successors were flushed. If undo cannot restore created on prior
        // rows, or restore succeeds but truncating appends fails, reopen would
        // index the successors (supersede dual-live) while a stale m_index /
        // error return would disagree — publish staged instead.
        const auto rolled_back = rollback(
            m_storage,
            m_db,
            original_size,
            status_positions);
        if(rolled_back == rollback_result::status_restore_failed
            or rolled_back == rollback_result::truncate_failed)
        {
            if(rolled_back == rollback_result::truncate_failed)
            {
                // Status restore left priors created beside durable successors.
                // Re-assert updated markers so the live chain matches staged.
                for(const auto position : status_positions)
                {
                    if(m_storage.fail())
                        break;

                    m_storage.clear();
                    m_storage.seekp(position, m_storage.beg);
                    m_storage << yar::db::updated;
                    if(m_storage.fail())
                        break;
                }
                m_storage.flush();
            }
            for(auto& entry : pending)
                documents += std::move(entry.new_document);
            undo.commit();
            assign_revision(revision, pending.front().metadata_record);
            return pending.size();
        }
        if(rolled_back != rollback_result::ok)
        {
            m_writable = false;
            return std::unexpected{db_error(
                db_error_code::rollback_failure,
                db_operation::update,
                "Update status write failed and could not be rolled back"s)};
        }
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::update,
            "Failed to mark previous document versions as updated"s)};
    }

    for(auto& entry : pending)
        documents += std::move(entry.new_document);
    undo.commit();
    assign_revision(revision, pending.front().metadata_record);
    return pending.size();
}

yar::db::db_result<std::size_t> yar::db::engine::destroy(
    std::string_view collection,
    const yar::db::object& selector,
    yar::db::object& documents,
    write_preconditions preconditions)
{
    using xson::fson::operator >>;
    using xson::fson::operator <<;

    auto lock = std::unique_lock{m_rwlock};

    if(not m_writable)
        return std::unexpected{db_error(
            db_error_code::rollback_failure,
            db_operation::destroy,
            "Database writes are disabled after an unsuccessful rollback"s)};

    documents = yar::db::object{yar::db::object::array{}};
    auto top = std::numeric_limits<yar::db::sequence_type>::max();
    if(selector.has("$top"s))
        top = selector["$top"s];

    auto positions = std::vector<position_type>{};
    const auto* index = find_index(m_index, collection);
    if(index == nullptr)
        return 0;

    for(const auto position : index->view(selector))
    {
        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        m_storage.clear();
        m_storage.seekg(position, m_storage.beg);
        m_storage >> metadata >> document;
        if(m_storage.fail())
            return std::unexpected{db_error(
                db_error_code::corrupt_storage,
                db_operation::destroy,
                "Failed to read a document selected for deletion"s)};
        if(document.match(selector))
        {
            if(not preconditions_met(metadata, preconditions))
                return std::unexpected{db_error(
                    db_error_code::precondition_failed,
                    db_operation::destroy,
                    "Write preconditions were not met"s)};

            // Same $top=0 pitfall as read: post-decrement never hits 0 when top
            // starts at 0, which would delete every matching document.
            if(top == 0)
                break;

            documents += std::move(document);
            positions.push_back(position);
            --top;
        }
    }

    if(positions.empty())
        return 0;

    auto file_size_error = std::error_code{};
    const auto original_size = std::filesystem::file_size(m_db, file_size_error);
    if(file_size_error)
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::destroy,
            "Failed to determine database size: "s + file_size_error.message())};

    auto undo = write_undo{m_index};
    auto& staged_index = undo[collection];
    auto* log = undo.log(collection);
    for(const auto& document : documents.get<yar::db::object::array>())
        staged_index.erase(document, log);

    for(const auto& document : documents.get<yar::db::object::array>())
    {
        if(not document.has("_id"s) or not document["_id"s].is_integer())
            return std::unexpected{db_error(
                db_error_code::corrupt_storage,
                db_operation::destroy,
                "Cannot append a delete record without an integer _id"s)};
    }

    // Append one small record per delete at the end. Do not seek back to the
    // earlier document: its bytes stay as they were. Reopen hides the id when
    // it reads this record. Same failbit discipline as a multi-update append:
    // do not clear() away a mid-loop write failure, or a later record would
    // mask it and we would publish a delete the file does not contain.
    m_storage.clear();
    m_storage.seekp(0, m_storage.end);
    for(const auto& document : documents.get<yar::db::object::array>())
    {
        if(m_storage.fail())
            break;

        auto metadata_record = yar::db::metadata{yar::db::metadata::deleted};
        metadata_record.collection = std::string{collection};
        auto marker = yar::db::object{{"_id"s, document["_id"s]}};
        m_storage << metadata_record << marker;
    }
    m_storage.flush();
    if(m_storage.fail())
    {
        // Nothing before original_size was rewritten. Truncating the tail
        // undoes the append. If the tail cannot be truncated and every delete
        // record is complete, reopen will hide those ids — publish the index.
        // A torn tail must not: publishing every erase hides ids whose marker
        // never landed, and a complete prefix would still delete those ids on
        // reopen. Neutralize that prefix and keep the live index.
        const auto rolled_back = rollback(
            m_storage,
            m_db,
            original_size,
            {});
        if(rolled_back == rollback_result::truncate_failed)
        {
            if(complete_appended_records(
                m_storage,
                m_db,
                original_size,
                positions.size()))
            {
                undo.commit();
                return positions.size();
            }
            neutralize_appended_records(m_storage, m_db, original_size);
            m_writable = false;
            return std::unexpected{db_error(
                db_error_code::rollback_failure,
                db_operation::destroy,
                "Delete append was incomplete and could not be rolled back"s)};
        }
        if(rolled_back != rollback_result::ok)
        {
            // Resize already put the file back, or the stream could not be
            // reopened. The markers are not durable. Leave the index unchanged.
            m_writable = false;
            return std::unexpected{db_error(
                db_error_code::rollback_failure,
                db_operation::destroy,
                "Delete append failed and could not be rolled back"s)};
        }
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::destroy,
            "Failed to append delete records"s)};
    }

    undo.commit();
    return positions.size();
}

yar::db::db_result<std::size_t> yar::db::engine::replace(
    std::string_view collection,
    const yar::db::object& selector,
    yar::db::object& document,
    write_preconditions preconditions,
    yar::db::document_revision* revision)
{
    auto lock = std::unique_lock{m_rwlock};
    return replace_impl(collection, selector, document, preconditions, revision);
}

yar::db::db_result<std::size_t> yar::db::engine::replace_impl(
    std::string_view collection,
    const yar::db::object& selector,
    yar::db::object& document,
    write_preconditions preconditions,
    yar::db::document_revision* revision)
{
    using xson::fson::operator >>;
    using xson::fson::operator <<;

    if(revision != nullptr)
        *revision = {};

    if(not m_writable)
        return std::unexpected{db_error(
            db_error_code::rollback_failure,
            db_operation::replace,
            "Database writes are disabled after an unsuccessful rollback"s)};

    auto positions = std::vector<position_type>{};
    auto old_documents = std::vector<object>{};
    auto chain_metadata = std::optional<yar::db::metadata>{};
    const auto* index = find_index(m_index, collection);
    if(index == nullptr)
        return 0;

    for(const auto position : index->view(selector))
    {
        auto metadata = yar::db::metadata{};
        auto old_document = yar::db::object{};
        m_storage.clear();
        m_storage.seekg(position, m_storage.beg);
        m_storage >> metadata >> old_document;
        if(m_storage.fail())
            return std::unexpected{db_error(
                db_error_code::corrupt_storage,
                db_operation::replace,
                "Failed to read a document selected for replacement"s)};
        if(old_document.match(selector))
        {
            if(not preconditions_met(metadata, preconditions))
                return std::unexpected{db_error(
                    db_error_code::precondition_failed,
                    db_operation::replace,
                    "Write preconditions were not met"s)};

            positions.push_back(position);
            old_documents.push_back(std::move(old_document));
            // Reuse the first matched record's metadata so operator<< chains
            // previous → old position (same as update_impl).
            if(not chain_metadata.has_value())
                chain_metadata = metadata;
        }
    }

    if(positions.empty())
        return 0;

    // replace appends a single successor. Matching multiple live rows would
    // tombstone every match while only one document remains — silent data loss.
    if(positions.size() > 1)
        return std::unexpected{db_error(
            db_error_code::conflict,
            db_operation::replace,
            "Replace requires a selector that matches exactly one document"s)};

    // Preserve the matched document's primary key when the replacement body
    // omits _id. index::update would otherwise assign a fresh sequence value,
    // silently moving the resource and orphaning callers of the old id.
    if(not document.has("_id"s))
        document["_id"s] = old_documents.front()["_id"s];

    auto file_size_error = std::error_code{};
    const auto original_size = std::filesystem::file_size(m_db, file_size_error);
    if(file_size_error)
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::replace,
            "Failed to determine database size: "s + file_size_error.message())};

    auto undo = write_undo{m_index};
    auto& staged_index = undo[collection];
    auto* log = undo.log(collection);
    for(const auto& old_document : old_documents)
        staged_index.erase(old_document, log);

    // Mirror create/update: do not let replace clobber another live primary key.
    // After erasing matched rows, contains_id only sees uninvolved documents.
    if(not document["_id"s].is_integer())
        return std::unexpected{db_error(
            db_error_code::conflict,
            db_operation::replace,
            "Document _id must be an integer"s)};

    const auto new_id = static_cast<sequence_type>(document["_id"s]);
    const auto old_id = static_cast<sequence_type>(old_documents.front()["_id"s]);
    // Same immutability as update_impl. Changing _id would tombstone the
    // matched row and insert under a new key — silent disappearance at the
    // original id (MCP/engine callers that omit HTTP's URL→body overwrite).
    if(new_id != old_id)
        return std::unexpected{db_error(
            db_error_code::conflict,
            db_operation::replace,
            "Document _id is immutable"s)};

    if(staged_index.contains_id(new_id))
        return std::unexpected{db_error(
            db_error_code::conflict,
            db_operation::replace,
            "Document with _id "s + std::to_string(new_id) + " already exists"s)};

    if(const auto clash = staged_index.conflicts_with(document))
        return std::unexpected{unique_error(db_operation::replace, *clash, false)};

    staged_index.update(document, log);

    auto metadata = *chain_metadata;
    m_storage.clear();
    m_storage.seekp(0, m_storage.end);
    m_storage << metadata << document;
    m_storage.flush();
    if(m_storage.fail())
    {
        const auto rolled_back = rollback(
            m_storage,
            m_db,
            original_size,
            {});
        // Complete successor remains on disk. Keep the index edits (and tombstone
        // the prior) so API and reopen agree. A torn successor must not tombstone
        // the prior — reopen would drop the incomplete tail and lose the row.
        if(rolled_back == rollback_result::truncate_failed)
        {
            if(complete_appended_records(m_storage, m_db, original_size, 1))
            {
                staged_index.insert(document, metadata.position, log);
                for(const auto position : positions)
                {
                    if(m_storage.fail())
                        break;

                    m_storage.clear();
                    m_storage.seekp(position, m_storage.beg);
                    m_storage << yar::db::updated;
                    if(m_storage.fail())
                        break;
                }
                m_storage.flush();
                undo.commit();
                assign_revision(revision, metadata);
                return positions.size();
            }
            neutralize_appended_records(m_storage, m_db, original_size);
            m_writable = false;
            return std::unexpected{db_error(
                db_error_code::rollback_failure,
                db_operation::replace,
                "Replacement append was incomplete and could not be rolled back"s)};
        }
        if(rolled_back != rollback_result::ok)
        {
            m_writable = false;
            return std::unexpected{db_error(
                db_error_code::rollback_failure,
                db_operation::replace,
                "Replacement append failed and could not be rolled back"s)};
        }
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::replace,
            "Failed to append and flush the replacement document"s)};
    }
    staged_index.insert(document, metadata.position, log);

    // Mark prior live versions as updated (not deleted) so history remains walkable.
    // Failbit discipline: do not clear() away a failed tombstone before the next.
    for(const auto position : positions)
    {
        if(m_storage.fail())
            break;

        m_storage.clear();
        m_storage.seekp(position, m_storage.beg);
        m_storage << yar::db::updated;
        if(m_storage.fail())
            break;
    }
    m_storage.flush();
    if(m_storage.fail())
    {
        // Replacement was flushed. If undo cannot restore created on prior
        // rows, or restore succeeds but truncating the successor fails, reopen
        // indexes the successor while a stale m_index / error return would
        // disagree — keep the index edits instead.
        const auto rolled_back = rollback(
            m_storage,
            m_db,
            original_size,
            positions);
        if(rolled_back == rollback_result::status_restore_failed
            or rolled_back == rollback_result::truncate_failed)
        {
            if(rolled_back == rollback_result::truncate_failed)
            {
                for(const auto position : positions)
                {
                    if(m_storage.fail())
                        break;

                    m_storage.clear();
                    m_storage.seekp(position, m_storage.beg);
                    m_storage << yar::db::updated;
                    if(m_storage.fail())
                        break;
                }
                m_storage.flush();
            }
            undo.commit();
            assign_revision(revision, metadata);
            return positions.size();
        }
        if(rolled_back != rollback_result::ok)
        {
            m_writable = false;
            return std::unexpected{db_error(
                db_error_code::rollback_failure,
                db_operation::replace,
                "Replacement status write failed and could not be rolled back"s)};
        }
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::replace,
            "Failed to mark replaced document versions as updated"s)};
    }

    undo.commit();
    assign_revision(revision, metadata);
    return positions.size();
}

yar::db::db_result<yar::db::put_outcome> yar::db::engine::put(
    std::string_view collection,
    const yar::db::object& selector,
    yar::db::object& document,
    put_preconditions preconditions,
    yar::db::document_revision* revision)
{
    using xson::fson::operator>>;

    auto lock = std::unique_lock{m_rwlock};

    if(revision != nullptr)
        *revision = {};

    // PUT resource identity is the selector's equality _id when present.
    // HTTP copies the URL id into the body; MCP replace_document and other
    // API callers must not silently auto-assign a different primary key (or
    // honor a mismatched body _id) on create — same class as upsert_impl.
    if(selector.has("_id"s) and selector["_id"s].is_integer())
        document["_id"s] = selector["_id"s];

    auto current_position = std::optional<position_type>{};
    if(const auto* index = find_index(m_index, collection); index != nullptr)
    {
        for(const auto position : index->view(selector))
        {
            auto metadata = yar::db::metadata{};
            auto existing = yar::db::object{};
            m_storage.clear();
            m_storage.seekg(position, m_storage.beg);
            m_storage >> metadata >> existing;
            if(m_storage.fail())
                return std::unexpected{db_error(
                    db_error_code::corrupt_storage,
                    db_operation::replace,
                    "Failed to read a document selected for put"s)};
            if(existing.match(selector))
            {
                current_position = metadata.position;
                break;
            }
        }
    }

    if(current_position.has_value())
    {
        if(preconditions.if_none_match_star
            or (preconditions.if_none_match_position.has_value()
                and *preconditions.if_none_match_position == *current_position))
        {
            return std::unexpected{db_error(
                db_error_code::precondition_failed,
                db_operation::replace,
                "Write preconditions were not met"s)};
        }

        auto replaced = replace_impl(
            collection, selector, document, preconditions.write, revision);
        if(not replaced)
            return std::unexpected{replaced.error()};
        if(*replaced == 0)
        {
            return std::unexpected{db_error(
                db_error_code::conflict,
                db_operation::replace,
                "Document not found"s)};
        }
        return put_outcome::replaced;
    }

    if(preconditions.require_existing)
    {
        return std::unexpected{db_error(
            db_error_code::precondition_failed,
            db_operation::create,
            "Write preconditions were not met"s)};
    }

    auto created = create_impl(collection, document, revision);
    if(not created)
        return std::unexpected{created.error()};
    return put_outcome::created;
}

bool yar::db::engine::history(std::string_view collection, const yar::db::object& selector, yar::db::object& documents)
{
    auto entries = std::vector<history_entry>{};
    const auto found = history(collection, selector, entries);
    documents = yar::db::object{yar::db::object::array{}};
    for(auto& entry : entries)
        documents += std::move(entry.document);
    return found;
}

bool yar::db::engine::history(
    std::string_view collection,
    const yar::db::object& selector,
    std::vector<history_entry>& entries)
{
    using xson::fson::operator >>;

    auto lock = std::shared_lock{m_rwlock};
    entries.clear();
    const auto* index = find_index(m_index, collection);
    if(index == nullptr)
        return false;

    auto reader = open_reader();

    // view() may over-scan (unindexed fields fall back to the full primary
    // range; some secondary ops are approximate). read/update/destroy/replace
    // all post-filter with match(); history must do the same or a selector
    // like {"name":"Ada"} returns every document's version chain.
    for(const auto live_position : index->view(selector))
    {
        auto metadata = yar::db::metadata{};
        auto document = yar::db::object{};
        reader.clear();
        reader.seekg(live_position, reader.beg);
        reader >> metadata >> document;
        if(not document.match(selector))
            continue;

        auto position = live_position;
        while(position >= 0)
        {
            entries.push_back(history_entry{
                std::move(document),
                metadata.timestamp,
                to_string(metadata.status)});
            position = metadata.previous;
            if(position < 0)
                break;
            metadata = yar::db::metadata{};
            document = yar::db::object{};
            reader.clear();
            reader.seekg(position, reader.beg);
            reader >> metadata >> document;
        }
    }

    return not entries.empty();
}

yar::db::db_result<std::size_t> yar::db::engine::upsert(
    std::string_view collection,
    const object& selector,
    object& updates,
    object& documents)
{
    auto lock = std::unique_lock{m_rwlock};
    return upsert_impl(collection, selector, updates, documents);
}

yar::db::db_result<std::size_t> yar::db::engine::upsert_impl(
    std::string_view collection,
    const object& selector,
    object& updates,
    object& documents)
{
    auto result = update_impl(collection, selector, updates, documents, {});
    if(not result)
        return std::unexpected{result.error()};
    if(*result > 0)
        return result;

    // Create path must honor an equality _id selector. Otherwise upsert(
    // {"_id": 42}, {"name": "Ada"}) silently inserts a different primary key
    // and retries keep creating duplicates.
    if(selector.has("_id"s) and not updates.has("_id"s) and selector["_id"s].is_integer())
        updates["_id"s] = selector["_id"s];

    auto created = create_impl(collection, updates);
    if(not created)
        return std::unexpected{created.error()};
    documents += updates;
    return 1;
}

yar::db::db_result<std::vector<yar::db::batch_item>> yar::db::engine::apply_group(
    const std::vector<batch_request>& requests)
{
    using xson::fson::operator >>;
    using xson::fson::operator <<;

    auto lock = std::unique_lock{m_rwlock};

    if(not m_writable)
        return std::unexpected{db_error(
            db_error_code::rollback_failure,
            db_operation::batch,
            "Database writes are disabled after an unsuccessful rollback"s)};

    if(requests.empty())
        return std::vector<batch_item>{};

    const auto fail = [](std::size_t index, db_error_code code, std::string message)
    {
        auto error = db_error{code, db_operation::batch, std::move(message)};
        error.request_index = index;
        return error;
    };

    const auto fail_unique = [&](std::size_t index, const unique_conflict& clash)
    {
        auto error = unique_error(db_operation::batch, clash, false);
        error.request_index = index;
        return error;
    };

    struct planned_append
    {
        std::string collection;
        object document;
        bool mark_updated = false;
        metadata metadata_record{};
        // Successor of an on-disk row. operator<< copies position into previous.
        std::optional<position_type> chain_from_position;
        // Successor of an earlier append in this group. That row's file position
        // exists once it has been written, which is before this slot.
        std::optional<std::size_t> chain_from_append;
    };

    // Update and replace mark the prior record updated after the commit.
    // A delete that stays appended leaves earlier bytes alone. A delete that a
    // later request in this group cancels is recorded here so the superseded
    // row is marked updated, the same as a normal update.
    struct prior_mark
    {
        position_type position;
    };

    struct appended_delete
    {
        std::string collection;
        std::int64_t id = 0;
        // The row this delete supersedes. A later recreate in the group drops
        // the delete and marks that row updated, the same as a normal update.
        // prior_position is an on-disk record. append_index is a version this
        // group has not written yet.
        std::optional<position_type> prior_position;
        std::optional<std::size_t> append_index;
    };

    struct item_plan
    {
        batch_effect effect{};
        object document;
        std::optional<std::size_t> append_index;
    };

    struct current_doc
    {
        bool found = false;
        bool corrupt = false;
        object document;
        metadata metadata_record{};
        std::optional<std::size_t> append_index;
    };

    auto undo = write_undo{m_index};
    auto appends = std::vector<planned_append>{};
    auto priors = std::vector<prior_mark>{};
    auto pending_deletes = std::vector<appended_delete>{};
    auto plans = std::vector<item_plan>{};
    auto live_appends = std::flat_map<std::pair<std::string, std::int64_t>, std::size_t>{};
    plans.reserve(requests.size());

    auto lookup = [&](const std::string& collection, std::int64_t id) mutable
    {
        auto current = current_doc{};
        const auto key = std::pair{collection, id};
        if(const auto overlay = live_appends.find(key); overlay != live_appends.end())
        {
            current.found = true;
            current.append_index = overlay->second;
            current.document = appends[overlay->second].document;
            current.metadata_record.collection = collection;
            current.metadata_record.status = metadata::created;
            current.metadata_record.position = -1;
            return current;
        }

        const auto* index = find_index(m_index, collection);
        if(index == nullptr or not index->contains_id(static_cast<sequence_type>(id)))
            return current;

        const auto position = index->position(static_cast<sequence_type>(id));
        if(not position.has_value() or *position < 0)
            return current;

        m_storage.clear();
        m_storage.seekg(*position, m_storage.beg);
        m_storage >> current.metadata_record >> current.document;
        if(m_storage.fail())
            current.corrupt = true;
        else
            current.found = true;
        return current;
    };

    const auto precondition_failed = [&](const current_doc& current, const put_preconditions& pre)
    {
        if(pre.if_none_match_star)
            return true;
        if(pre.if_none_match_position.has_value()
            and current.metadata_record.position == *pre.if_none_match_position)
            return true;
        return not preconditions_met(current.metadata_record, pre.write);
    };

    for(std::size_t index = 0; index < requests.size(); ++index)
    {
        const auto& request = requests[index];
        if(request.collection.empty() or request.collection.starts_with('_'))
            return std::unexpected{fail(index, db_error_code::conflict, "Collection is reserved"s)};

        if(request.method != batch_method::create and not request.id.has_value())
            return std::unexpected{fail(index, db_error_code::conflict, "Document id is required"s)};

        const auto remember = [&](batch_effect effect, object document, std::optional<std::size_t> append_index)
        {
            auto plan = item_plan{};
            plan.effect = effect;
            plan.document = std::move(document);
            plan.append_index = append_index;
            plans.push_back(std::move(plan));
        };

        const auto queue_append = [&](
            object document,
            batch_effect effect,
            const object* prior = nullptr,
            std::optional<position_type> chain_from_position = std::nullopt,
            std::optional<std::size_t> chain_from_append = std::nullopt)
        {
            const auto id = static_cast<std::int64_t>(document["_id"s]);
            // A later create or upsert in this group puts the id back. Drop the
            // delete so it is not appended after the new version, and mark the
            // superseded row updated so $deltaToken does not keep emitting it.
            // The new row continues that version's history chain.
            const auto adopt_chain = not chain_from_position.has_value()
                and not chain_from_append.has_value();
            for(auto pending = pending_deletes.begin(); pending != pending_deletes.end();)
            {
                if(pending->collection != request.collection or pending->id != id)
                {
                    ++pending;
                    continue;
                }
                if(pending->append_index.has_value())
                {
                    appends[*pending->append_index].mark_updated = true;
                    if(adopt_chain)
                    {
                        chain_from_append = *pending->append_index;
                        chain_from_position.reset();
                    }
                }
                else if(pending->prior_position.has_value())
                {
                    priors.push_back({*pending->prior_position});
                    if(adopt_chain)
                    {
                        chain_from_position = *pending->prior_position;
                        chain_from_append.reset();
                    }
                }
                pending = pending_deletes.erase(pending);
            }
            auto* log = undo.log(request.collection);
            auto& collection_index = undo[request.collection];
            // A negative position until the group is written. -1 stays "no
            // file position" for If-Match.
            const auto placeholder = static_cast<position_type>(
                -static_cast<position_type>(appends.size()) - 2);
            if(prior != nullptr)
                collection_index.replace(*prior, document, placeholder, log);
            else
                collection_index.insert(document, placeholder, log);
            const auto slot = appends.size();
            auto planned = planned_append{};
            planned.collection = request.collection;
            planned.document = document;
            planned.chain_from_position = chain_from_position;
            planned.chain_from_append = chain_from_append;
            appends.push_back(std::move(planned));
            live_appends[{request.collection, id}] = slot;
            remember(effect, std::move(document), slot);
        };

        if(request.method == batch_method::create)
        {
            if(request.preconditions.require_existing)
                return std::unexpected{fail(
                    index, db_error_code::precondition_failed, "Write preconditions were not met"s)};

            auto document = request.body;
            auto explicit_id = std::optional<std::int64_t>{};
            if(document.has("_id"s))
            {
                if(not document["_id"s].is_integer())
                    return std::unexpected{fail(
                        index, db_error_code::conflict, "Document _id must be an integer"s)};
                explicit_id = static_cast<std::int64_t>(document["_id"s]);
            }

            if(explicit_id.has_value())
            {
                auto current = lookup(request.collection, *explicit_id);
                if(current.corrupt)
                    return std::unexpected{fail(
                        index, db_error_code::corrupt_storage, "Failed to read a document selected for create"s)};
                if(current.found)
                {
                    if(precondition_failed(current, request.preconditions))
                        return std::unexpected{fail(
                            index, db_error_code::precondition_failed, "Write preconditions were not met"s)};
                    return std::unexpected{fail(
                        index,
                        db_error_code::conflict,
                        "Document with _id "s + std::to_string(*explicit_id) + " already exists"s)};
                }
            }

            undo[request.collection].update(document, undo.log(request.collection));
            if(const auto clash = undo[request.collection].conflicts_with(document))
                return std::unexpected{fail_unique(index, *clash)};
            queue_append(std::move(document), batch_effect::created);
            continue;
        }

        const auto id = *request.id;
        auto current = lookup(request.collection, id);
        if(current.corrupt)
            return std::unexpected{fail(
                index, db_error_code::corrupt_storage, "Failed to read a document selected for the group"s)};

        if(request.method == batch_method::destroy)
        {
            if(not current.found)
                return std::unexpected{fail(index, db_error_code::not_found, "Document not found"s)};
            if(precondition_failed(current, request.preconditions))
                return std::unexpected{fail(
                    index, db_error_code::precondition_failed, "Write preconditions were not met"s)};

            auto tombstone = appended_delete{};
            tombstone.collection = request.collection;
            tombstone.id = id;
            if(current.append_index.has_value())
                tombstone.append_index = *current.append_index;
            else if(current.metadata_record.position >= 0)
                tombstone.prior_position = static_cast<position_type>(current.metadata_record.position);
            pending_deletes.push_back(std::move(tombstone));
            undo[request.collection].erase(current.document, undo.log(request.collection));
            live_appends.erase({request.collection, id});
            remember(batch_effect::deleted, current.document, std::nullopt);
            continue;
        }

        if(request.method == batch_method::replace or request.method == batch_method::update)
        {
            if(not current.found)
            {
                if(request.method == batch_method::update or request.preconditions.require_existing)
                {
                    const auto code = request.method == batch_method::update
                        ? db_error_code::not_found
                        : db_error_code::precondition_failed;
                    const auto message = request.method == batch_method::update
                        ? "Document not found"s
                        : "Write preconditions were not met"s;
                    return std::unexpected{fail(index, code, message)};
                }

                auto document = request.body;
                document["_id"s] = id;
                undo[request.collection].update(document, undo.log(request.collection));
                if(const auto clash = undo[request.collection].conflicts_with(document))
                    return std::unexpected{fail_unique(index, *clash)};
                queue_append(std::move(document), batch_effect::created);
                continue;
            }

            if(precondition_failed(current, request.preconditions))
                return std::unexpected{fail(
                    index, db_error_code::precondition_failed, "Write preconditions were not met"s)};

            if(request.method == batch_method::update and request.body.has("_id"s))
            {
                if(not request.body["_id"s].is_integer()
                    or static_cast<std::int64_t>(request.body["_id"s]) != id)
                    return std::unexpected{fail(
                        index, db_error_code::conflict, "Document _id is immutable"s)};
            }

            auto document = request.method == batch_method::update
                ? current.document
                : request.body;
            if(request.method == batch_method::update)
            {
                auto updates = request.body;
                document += std::move(updates);
            }
            document["_id"s] = id;

            auto chain_from_position = std::optional<position_type>{};
            auto chain_from_append = std::optional<std::size_t>{};
            if(current.append_index.has_value())
            {
                appends[*current.append_index].mark_updated = true;
                chain_from_append = *current.append_index;
            }
            else
            {
                priors.push_back({current.metadata_record.position});
                chain_from_position = current.metadata_record.position;
            }

            undo[request.collection].update(document, undo.log(request.collection));
            if(const auto clash = undo[request.collection].conflicts_with(document))
                return std::unexpected{fail_unique(index, *clash)};
            const auto effect = request.method == batch_method::update
                ? batch_effect::updated
                : batch_effect::replaced;
            queue_append(
                std::move(document),
                effect,
                &current.document,
                chain_from_position,
                chain_from_append);
            continue;
        }
    }

    auto file_size_error = std::error_code{};
    const auto original_size = std::filesystem::file_size(m_db, file_size_error);
    if(file_size_error)
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::batch,
            "Failed to determine database size: "s + file_size_error.message())};

    m_storage.clear();
    auto begin_metadata = metadata{metadata::group_begin};
    begin_metadata.collection = "_batch"s;
    auto begin_document = object{};
    m_storage.seekp(0, m_storage.end);
    m_storage << begin_metadata << begin_document;
    auto writes_ok = not m_storage.fail();

    for(auto& item : appends)
    {
        if(not writes_ok or m_storage.fail())
        {
            writes_ok = false;
            break;
        }

        m_storage.clear();
        m_storage.seekp(0, m_storage.end);
        // Same chain as update_impl / replace_impl: seed position with the prior
        // row so operator<< stores it as previous. A fresh metadata would record
        // previous = -1 and GET history would stop after this version.
        item.metadata_record = metadata{item.collection};
        if(item.chain_from_append.has_value())
        {
            const auto prior_position = appends[*item.chain_from_append].metadata_record.position;
            if(prior_position >= 0)
                item.metadata_record.position = prior_position;
        }
        else if(item.chain_from_position.has_value())
            item.metadata_record.position = *item.chain_from_position;
        m_storage << item.metadata_record << item.document;
        if(m_storage.fail())
            writes_ok = false;
    }

    for(const auto& item : pending_deletes)
    {
        if(not writes_ok or m_storage.fail())
        {
            writes_ok = false;
            break;
        }

        m_storage.clear();
        m_storage.seekp(0, m_storage.end);
        auto metadata_record = metadata{metadata::deleted};
        metadata_record.collection = item.collection;
        auto marker = object{{"_id"s, static_cast<xson::integer_type>(item.id)}};
        m_storage << metadata_record << marker;
        if(m_storage.fail())
            writes_ok = false;
    }

    auto commit_written = false;
    if(writes_ok)
    {
        auto updated = object{object::array{}};
        auto deleted = object{object::array{}};
        const auto push_position = [](object& list, position_type position)
        {
            list.get<object::array>().push_back(
                object{static_cast<xson::integer_type>(position)});
        };
        for(const auto& prior : priors)
            push_position(updated, prior.position);
        for(const auto& item : appends)
        {
            if(item.mark_updated)
                push_position(updated, item.metadata_record.position);
        }

        auto commit_document = object{};
        commit_document["updated"s] = std::move(updated);
        commit_document["deleted"s] = std::move(deleted);
        auto commit_metadata = metadata{metadata::group_commit};
        commit_metadata.collection = "_batch"s;
        m_storage.clear();
        m_storage.seekp(0, m_storage.end);
        m_storage << commit_metadata << commit_document;
        commit_written = not m_storage.fail();
        writes_ok = commit_written;
    }

    m_storage.flush();
    if(not writes_ok or m_storage.fail())
    {
        const auto rolled_back = rollback(m_storage, m_db, original_size, {});
        const auto full_count = appends.size() + pending_deletes.size() + 2;
        if(rolled_back == rollback_result::truncate_failed
            and commit_written
            and complete_appended_records(m_storage, m_db, original_size, full_count))
        {
            writes_ok = true;
        }
        else
        {
            if(rolled_back == rollback_result::truncate_failed)
                neutralize_appended_records(m_storage, m_db, original_size);
            if(rolled_back != rollback_result::ok)
                m_writable = false;
            const auto code = rolled_back == rollback_result::ok
                ? db_error_code::io_failure
                : db_error_code::rollback_failure;
            const auto message = rolled_back == rollback_result::ok
                ? "Failed to append and flush the group"s
                : "Group append failed and could not be rolled back"s;
            return std::unexpected{db_error(code, db_operation::batch, message)};
        }
    }

    auto place_live = [&]()
    {
        for(const auto& slot : live_appends | std::views::values)
        {
            auto& item = appends[slot];
            auto* log = undo.log(item.collection);
            auto& collection_index = undo[item.collection];
            collection_index.replace(item.document, item.document, item.metadata_record.position, log);
        }
    };

    auto mark_status = [&](position_type position, metadata::action status) mutable
    {
        if(m_storage.fail())
            return;
        m_storage.clear();
        m_storage.seekp(position, m_storage.beg);
        m_storage << metadata{status};
    };

    for(const auto& prior : priors)
        mark_status(prior.position, metadata::updated);
    for(const auto& item : appends)
    {
        if(item.mark_updated)
            mark_status(item.metadata_record.position, metadata::updated);
    }
    m_storage.flush();
    if(m_storage.fail())
    {
        m_storage.clear();
        for(const auto& prior : priors)
            mark_status(prior.position, metadata::updated);
        for(const auto& item : appends)
        {
            if(item.mark_updated)
                mark_status(item.metadata_record.position, metadata::updated);
        }
        m_storage.flush();
        if(m_storage.fail())
        {
            place_live();
            undo.commit();
            m_writable = false;
            return std::unexpected{db_error(
                db_error_code::rollback_failure,
                db_operation::batch,
                "Group commit is durable but tombstones could not be written"s)};
        }
    }

    place_live();
    undo.commit();

    auto items = std::vector<batch_item>{};
    items.reserve(plans.size());
    for(const auto& plan : plans)
    {
        auto item = batch_item{};
        item.effect = plan.effect;
        item.document = plan.document;
        if(plan.append_index.has_value())
            assign_revision(&item.revision, appends[*plan.append_index].metadata_record);
        items.push_back(std::move(item));
    }
    return items;
}

yar::db::db_result<yar::db::delta_feed> yar::db::engine::delta(
    std::string_view collection,
    std::int64_t since)
{
    using xson::fson::operator >>;

    auto lock = std::shared_lock{m_rwlock};
    if(since < 0)
        return std::unexpected{db_error(
            db_error_code::invalid_argument,
            db_operation::read,
            "Unknown $deltaToken"s)};

    auto size_error = std::error_code{};
    const auto file_size = std::filesystem::file_size(m_db, size_error);
    if(size_error)
        return std::unexpected{db_error(
            db_error_code::io_failure,
            db_operation::read,
            "Failed to determine database size: "s + size_error.message())};

    if(static_cast<std::uintmax_t>(since) > file_size)
        return std::unexpected{db_error(
            db_error_code::invalid_argument,
            db_operation::read,
            "Unknown $deltaToken"s)};

    auto reader = open_reader();
    auto feed = delta_feed{};
    auto cursor = std::streamoff{0};
    auto landed = since == 0;
    const auto unknown = []
    {
        return std::unexpected{db_error(
            db_error_code::invalid_argument,
            db_operation::read,
            "Unknown $deltaToken"s)};
    };
    const auto corrupt = []
    {
        return std::unexpected{db_error(
            db_error_code::corrupt_storage,
            db_operation::read,
            "Failed to read a stored record"s)};
    };

    while(reader.peek() != std::char_traits<char>::eof())
    {
        const auto start = reader.tellg();
        if(start < 0)
            return corrupt();

        const auto start_offset = static_cast<std::uintmax_t>(start);
        if(start_offset == static_cast<std::uintmax_t>(since))
            landed = true;
        else if(not landed and start_offset > static_cast<std::uintmax_t>(since))
            return unknown();

        auto metadata = yar::db::metadata{};
        auto document = object{};
        try
        {
            reader >> metadata >> document;
        }
        catch(const std::runtime_error&)
        {
            return corrupt();
        }
        if(reader.fail())
            return corrupt();

        cursor = reader.tellg();
        if(cursor <= start)
            return corrupt();

        if(not landed or metadata.collection != collection or is_group_marker(metadata.status))
            continue;
        if(metadata.status == metadata::updated)
            continue;

        if(metadata.status == metadata::deleted)
        {
            if(not is_appended_delete_marker(document))
                continue;
            auto change = delta_change{};
            change.removed = true;
            change.document = object{{"_id"s, document["_id"s]}};
            feed.changes.push_back(std::move(change));
            continue;
        }

        if(metadata.status != metadata::created)
            continue;

        auto change = delta_change{};
        change.document = std::move(document);
        feed.changes.push_back(std::move(change));
    }

    if(not landed)
    {
        if(static_cast<std::uintmax_t>(since) != file_size
            or static_cast<std::uintmax_t>(cursor) != file_size)
            return unknown();
    }

    feed.token = static_cast<std::int64_t>(cursor);
    return feed;
}
