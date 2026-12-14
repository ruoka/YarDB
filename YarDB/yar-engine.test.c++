// Copyright (c) 2025-2026 Kaius Ruokonen. All rights reserved.
// SPDX-License-Identifier: MIT
// See the LICENSE file in the project root for full license text.

module;
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <csignal>
#include <unistd.h>
module yar;
import :engine;
import :metadata;
import tester;
import std;
import xson;

namespace yar::engine_unit_test {

using namespace std;
using namespace xson;

class fixture
{
public:
    fixture(string_view f) : file{f}
    {
        // Remove any existing PID file
        string pid_file = string{file} + ".pid";
        remove(pid_file.c_str());

        auto fs = fstream{};
        fs.open(file,ios::out);
        fs.close();
    }

    ~fixture()
    {
        remove(file.c_str());
        // Also remove the PID lock file
        string pid_file = string{file} + ".pid";
        remove(pid_file.c_str());
    }
private:
    std::string file;
};

void dump(yar::db::engine& engine, std::string_view collection)
{
    auto all = object{}, documents = object{};
    engine.read(collection, all, documents);
    clog << "Dump " << collection << ":\n" << json::stringify(documents) << endl;
};

#if defined(__linux__)
// Bytes one successor adds after the same two creates the failure test uses.
// The live file's first append is that record, so the file-size cap stops on
// its boundary. LD_PRELOAD + /proc/self/exe — Linux only; keep the TU building on macOS.
std::uintmax_t failed_append_successor_bytes()
{
    using namespace tester::basic;
    using namespace tester::assertions;

    const auto scratch = "./engine_failed_append_measure.db"s;
    const auto setup = fixture{scratch};
    constexpr auto collection = "kept"s;
    auto engine = yar::db::engine{scratch};
    auto ada = object{{"name"s, "ada"s}};
    auto bea = object{{"name"s, "bea"s}};
    require_true(engine.create(collection, ada).has_value());
    require_true(engine.create(collection, bea).has_value());
    const auto before = std::filesystem::file_size(scratch);
    auto patch = object{{"rev"s, xson::integer_type{2}}};
    require_eq(engine.update(collection, object{{"_id"s, ada["_id"s]}}, patch).value(), 1u);
    const auto after = std::filesystem::file_size(scratch);
    require_gt(after, before);
    return after - before;
}

struct file_size_limit
{
    file_size_limit() = default;
    file_size_limit(const file_size_limit&) = delete;
    file_size_limit& operator=(const file_size_limit&) = delete;

    rlimit previous{};
    struct sigaction saved{};
    bool armed = false;

    void arm(rlim_t cap)
    {
        using namespace tester::basic;
        using namespace tester::assertions;

        require_eq(getrlimit(RLIMIT_FSIZE, &previous), 0);
        struct sigaction ignore{};
        ignore.sa_handler = SIG_IGN;
        require_eq(sigaction(SIGXFSZ, &ignore, &saved), 0);
        auto limited = previous;
        limited.rlim_cur = cap;
        require_eq(setrlimit(RLIMIT_FSIZE, &limited), 0);
        armed = true;
    }

    ~file_size_limit()
    {
        if(not armed)
            return;
        setrlimit(RLIMIT_FSIZE, &previous);
        sigaction(SIGXFSZ, &saved, nullptr);
    }
};

// The parent runs this in a child whose truncate() fails on the live file, so
// the append cannot be shrunk back. The child is the only place the limit and
// the interposition are armed.
void failed_append_keeps_live_document(std::uintmax_t delta)
{
    using namespace tester::basic;
    using namespace tester::assertions;
    using xson::fson::operator>>;

    const auto test_file = "./engine_failed_append_live.db"s;
    const auto setup = fixture{test_file};
    constexpr auto collection = "kept"s;
    auto ada_id = xson::integer_type{0};
    auto bea_id = xson::integer_type{0};
    auto original_size = std::uintmax_t{0};
    {
        auto engine = yar::db::engine{test_file};
        auto ada = object{{"name"s, "ada"s}};
        auto bea = object{{"name"s, "bea"s}};
        require_true(engine.create(collection, ada).has_value());
        require_true(engine.create(collection, bea).has_value());
        ada_id = ada["_id"s];
        bea_id = bea["_id"s];
        original_size = std::filesystem::file_size(test_file);

        auto result = yar::db::db_result<std::size_t>{};
        {
            file_size_limit limit;
            limit.arm(static_cast<rlim_t>(original_size + delta));
            result = engine.update(collection, object{}, object{{"rev"s, xson::integer_type{2}}});
        }
        require_eq(result.has_value(), false);
        require_eq(result.error().code, yar::db::db_error_code::rollback_failure);
        require_eq(result.error().message, "Update append was incomplete and could not be rolled back"s);
        require_eq(std::filesystem::file_size(test_file), original_size + delta);
    }

    auto created = 0;
    auto neutralized = 0;
    auto storage = std::ifstream{test_file, std::ios::binary};
    while(storage.peek() != std::char_traits<char>::eof())
    {
        auto metadata = yar::db::metadata{};
        auto document = object{};
        storage >> metadata >> document;
        require_true(static_cast<bool>(storage));
        if(metadata.collection != collection)
            continue;
        if(document.has("rev"s))
        {
            require_eq(metadata.status, yar::db::metadata::updated);
            ++neutralized;
        }
        else
        {
            require_eq(metadata.status, yar::db::metadata::created);
            ++created;
        }
    }
    require_eq(created, 2);
    require_eq(neutralized, 1);

    auto reopened = yar::db::engine{test_file};
    auto ada = object{};
    require_true(reopened.read(collection, object{{"_id"s, ada_id}}, ada));
    require_eq(ada.size(), 1u);
    require_eq(static_cast<string>(ada[0]["name"s]), "ada"s);
    require_eq(ada[0].has("rev"s), false);
    auto bea = object{};
    require_true(reopened.read(collection, object{{"_id"s, bea_id}}, bea));
    require_eq(bea.size(), 1u);
    require_eq(static_cast<string>(bea[0]["name"s]), "bea"s);
    require_eq(bea[0].has("rev"s), false);
    require_eq(reopened.count(collection, object{}), 2u);
}

int spawn_failed_truncate_child(std::string_view test_name, std::string_view truncate_needle)
{
    using namespace tester::basic;
    using namespace tester::assertions;

    const auto source = "/tmp/yardb-fail-truncate.c"s;
    const auto library = "/tmp/yardb-fail-truncate.so"s;
    {
        auto out = std::ofstream{source};
        out << R"c(#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int truncate(const char* path, off_t length)
{
    const char* needle = getenv("YARDB_FAIL_TRUNCATE");
    if(needle != 0 && strstr(path, needle) != 0)
    {
        errno = EIO;
        return -1;
    }
    int (*real_truncate)(const char*, off_t) = dlsym(RTLD_NEXT, "truncate");
    return real_truncate(path, length);
}
)c";
        require_true(static_cast<bool>(out));
    }
    const auto compile = "clang -shared -fPIC -O2 -o " + library + " " + source + " -ldl";
    require_eq(std::system(compile.c_str()), 0);

    auto exe = std::filesystem::read_symlink("/proc/self/exe").string();
    int pipefd[2] = {-1, -1};
    require_eq(pipe(pipefd), 0);
    auto actions = posix_spawn_file_actions_t{};
    require_eq(posix_spawn_file_actions_init(&actions), 0);
    posix_spawn_file_actions_addclose(&actions, pipefd[0]);
    posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, pipefd[1]);

    auto env_storage = std::vector<std::string>{};
    for(char** entry = environ; *entry != nullptr; ++entry)
    {
        auto item = std::string{*entry};
        if(item.starts_with("LD_PRELOAD="sv)
            or item.starts_with("YARDB_FAILED_APPEND_CHILD="sv)
            or item.starts_with("YARDB_FAIL_TRUNCATE="sv))
            continue;
        env_storage.push_back(std::move(item));
    }
    env_storage.push_back("YARDB_FAILED_APPEND_CHILD=1"s);
    env_storage.push_back("YARDB_FAIL_TRUNCATE="s + std::string{truncate_needle});
    env_storage.push_back("LD_PRELOAD=" + library);
    auto envp = std::vector<char*>{};
    for(auto& item : env_storage)
        envp.push_back(item.data());
    envp.push_back(nullptr);

    auto arg1 = "--jobs=1"s;
    auto arg2 = std::string{test_name};
    char* argv[] = {exe.data(), arg1.data(), arg2.data(), nullptr};
    auto pid = pid_t{0};
    const auto spawned = posix_spawn(&pid, exe.c_str(), &actions, nullptr, argv, envp.data());
    posix_spawn_file_actions_destroy(&actions);
    require_eq(close(pipefd[1]), 0);
    pipefd[1] = -1;
    require_eq(spawned, 0);
    require_eq(fcntl(pipefd[0], F_SETFL, O_NONBLOCK), 0);

    auto output = std::string{};
    auto status = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{60};
    while(true)
    {
        auto ready = pollfd{pipefd[0], POLLIN, 0};
        poll(&ready, 1, 50);
        auto buf = std::array<char, 4096>{};
        while(true)
        {
            const auto n = read(pipefd[0], buf.data(), buf.size());
            if(n > 0)
                output.append(buf.data(), static_cast<std::size_t>(n));
            else
                break;
        }
        auto raw = 0;
        if(waitpid(pid, &raw, WNOHANG) == pid)
        {
            status = WIFEXITED(raw) ? WEXITSTATUS(raw) : 1;
            break;
        }
        if(std::chrono::steady_clock::now() > deadline)
        {
            kill(pid, SIGKILL);
            waitpid(pid, &raw, 0);
            output += "\nchild timed out\n"s;
            status = 1;
            break;
        }
    }
    close(pipefd[0]);
    if(status != 0)
        clog << output << endl;
    return status;
}

std::uintmax_t failed_delete_marker_bytes()
{
    using namespace tester::basic;
    using namespace tester::assertions;

    const auto scratch = "./engine_failed_delete_measure.db"s;
    const auto setup = fixture{scratch};
    constexpr auto collection = "kept"s;
    auto engine = yar::db::engine{scratch};
    auto ada = object{{"name"s, "ada"s}};
    auto bea = object{{"name"s, "bea"s}};
    require_true(engine.create(collection, ada).has_value());
    require_true(engine.create(collection, bea).has_value());
    const auto before = std::filesystem::file_size(scratch);
    auto documents = object{};
    require_eq(engine.destroy(collection, object{{"_id"s, ada["_id"s]}}, documents).value(), 1u);
    const auto after = std::filesystem::file_size(scratch);
    require_gt(after, before);
    return after - before;
}

// Two deletes, room for one marker. The complete marker must not hide its
// row, and the row whose marker never landed must stay visible too.
void failed_delete_keeps_live_documents(std::uintmax_t marker_bytes)
{
    using namespace tester::basic;
    using namespace tester::assertions;
    using xson::fson::operator>>;

    const auto test_file = "./engine_failed_delete_live.db"s;
    const auto setup = fixture{test_file};
    constexpr auto collection = "kept"s;
    auto ada_id = xson::integer_type{0};
    auto bea_id = xson::integer_type{0};
    auto original_size = std::uintmax_t{0};
    {
        auto engine = yar::db::engine{test_file};
        auto ada = object{{"name"s, "ada"s}};
        auto bea = object{{"name"s, "bea"s}};
        require_true(engine.create(collection, ada).has_value());
        require_true(engine.create(collection, bea).has_value());
        ada_id = ada["_id"s];
        bea_id = bea["_id"s];
        original_size = std::filesystem::file_size(test_file);

        auto documents = object{};
        auto result = yar::db::db_result<std::size_t>{};
        {
            file_size_limit limit;
            limit.arm(static_cast<rlim_t>(original_size + marker_bytes));
            result = engine.destroy(collection, object{}, documents);
        }
        require_eq(result.has_value(), false);
        require_eq(result.error().code, yar::db::db_error_code::rollback_failure);
        require_eq(result.error().message, "Delete append was incomplete and could not be rolled back"s);
        require_eq(std::filesystem::file_size(test_file), original_size + marker_bytes);

        auto still_ada = object{};
        require_true(engine.read(collection, object{{"_id"s, ada_id}}, still_ada));
        require_eq(still_ada.size(), 1u);
        require_eq(static_cast<string>(still_ada[0]["name"s]), "ada"s);
        auto still_bea = object{};
        require_true(engine.read(collection, object{{"_id"s, bea_id}}, still_bea));
        require_eq(still_bea.size(), 1u);
        require_eq(static_cast<string>(still_bea[0]["name"s]), "bea"s);
        require_eq(engine.count(collection, object{}), 2u);
    }

    auto created = 0;
    auto neutralized = 0;
    auto storage = std::ifstream{test_file, std::ios::binary};
    while(storage.peek() != std::char_traits<char>::eof())
    {
        auto metadata = yar::db::metadata{};
        auto document = object{};
        storage >> metadata >> document;
        require_true(static_cast<bool>(storage));
        if(metadata.collection != collection)
            continue;
        if(document.has("name"s))
        {
            require_eq(metadata.status, yar::db::metadata::created);
            ++created;
        }
        else
        {
            require_eq(metadata.status, yar::db::metadata::updated);
            require_true(document.has("_id"s));
            ++neutralized;
        }
    }
    require_eq(created, 2);
    require_eq(neutralized, 1);

    auto reopened = yar::db::engine{test_file};
    auto ada = object{};
    require_true(reopened.read(collection, object{{"_id"s, ada_id}}, ada));
    require_eq(ada.size(), 1u);
    require_eq(static_cast<string>(ada[0]["name"s]), "ada"s);
    auto bea = object{};
    require_true(reopened.read(collection, object{{"_id"s, bea_id}}, bea));
    require_eq(bea.size(), 1u);
    require_eq(static_cast<string>(bea[0]["name"s]), "bea"s);
    require_eq(reopened.count(collection, object{}), 2u);
}
#endif // defined(__linux__)

auto test_set()
{
    using namespace tester::basic;
    using namespace tester::assertions;

    test_case("database engine CRUD functions are working, [yardb]") = []
    {
        const auto test_file = "./engine_test.db";
        const auto setup = fixture{test_file};

        section("Create1") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                selector = object{},
                documents = object{};
            require_true(engine.create("Create1"s, document).has_value());
            dump(engine, "Create1"s);
            require_true(engine.read("Create1"s, selector, documents));
            require_true(1u == documents.size());
            std::clog << json::stringify(documents[0]) << std::endl;
            require_true(documents[0].match(document));
        };

        section("StorageLockRejectsConcurrentOpen") = []
        {
            const auto test_file = "./engine_lock_concurrent_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};

            require_throws([test_file]
            {
                auto second = yar::db::engine{test_file};
            });
        };

        section("StorageLockReleasesOnDestruction") = []
        {
            const auto test_file = "./engine_lock_release_test.db";
            const auto setup = fixture{test_file};
            {
                auto engine = yar::db::engine{test_file};
                require_true(std::filesystem::exists(test_file + ".pid"s));
            }

            require_false(std::filesystem::exists(test_file + ".pid"s));
            auto reopened = yar::db::engine{test_file};
        };

        section("StorageLockOwnershipMovesWithEngine") = []
        {
            const auto test_file = "./engine_lock_move_test.db";
            const auto setup = fixture{test_file};
            {
                auto original = yar::db::engine{test_file};
                auto moved = std::move(original);
                require_throws([test_file]
                {
                    auto second = yar::db::engine{test_file};
                });
            }

            auto reopened = yar::db::engine{test_file};
        };

        section("ExistingStorageLockRequiresManualRecovery") = []
        {
            const auto test_file = "./engine_lock_stale_test.db";
            const auto setup = fixture{test_file};
            const auto lock_file = test_file + ".pid"s;
            {
                auto stale = std::ofstream{lock_file};
                stale << "stale\n";
            }

            require_throws([test_file]
            {
                auto engine = yar::db::engine{test_file};
            });

            require_true(std::filesystem::remove(lock_file));
            auto recovered = yar::db::engine{test_file};
        };

        section("TruncatedTailRecoversLastCompleteRecord") = []
        {
            const auto test_file = "./engine_truncated_tail_test.db";
            const auto setup = fixture{test_file};
            auto last_complete = std::uintmax_t{0};
            {
                auto engine = yar::db::engine{test_file};
                auto first = object{{"value"s, 1ll}},
                    second = object{{"value"s, 2ll}};
                require_true(engine.create("TruncatedTail"s, first).has_value());
                last_complete = std::filesystem::file_size(test_file);
                require_true(engine.create("TruncatedTail"s, second).has_value());
            }

            const auto truncated_size = std::filesystem::file_size(test_file) - 4;
            std::filesystem::resize_file(test_file, truncated_size);

            auto recovered = yar::db::engine{test_file};
            auto documents = object{};
            require_true(recovered.read("TruncatedTail"s, object{}, documents));
            require_eq(documents.size(), 1u);
            require_eq(documents[0]["value"s], xson::integer_type{1});
            require_eq(std::filesystem::file_size(test_file), last_complete);
        };

        section("InvalidRecordStatusFailsClosed") = []
        {
            const auto test_file = "./engine_corrupt_status_test.db";
            const auto setup = fixture{test_file};
            {
                auto engine = yar::db::engine{test_file};
                auto document = object{{"value"s, 1ll}};
                require_true(engine.create("CorruptStatus"s, document).has_value());
            }

            const auto original_size = std::filesystem::file_size(test_file);
            {
                auto file = std::fstream{test_file, std::ios::in | std::ios::out | std::ios::binary};
                file.seekp(0);
                file.put('X');
                file.flush();
            }

            require_throws([test_file]
            {
                auto engine = yar::db::engine{test_file};
            });
            require_eq(std::filesystem::file_size(test_file), original_size);
        };

        section("Create9") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            for(auto i = 1u; i < 10u; ++i)
            {
                auto document = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                    all = object{},
                    documents = object{};
                require_true(engine.create("Create9"s, document).has_value());
                dump(engine, "Create9"s);
                require_true(engine.read("Create9"s, all, documents));
                require_true(i == documents.size());
                require_true(documents[i-1].match(document));
            }
        };

        section("ReadEmptyCollection") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto selector = object{}, documents = object{};
            require_false(engine.read("ReadEmptyCollection"s, selector, documents));
            dump(engine, "ReadEmptyCollection"s);
            require_true(documents.is_array());
            require_true(0u == documents.size());
        };

        section("UpdateEmptyCollection") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto selector = object{}, document = object{}, documents = object{};
            require_eq(engine.update("UpdateEmptyCollection"s, selector, document).value(), 0u);
            require_false(engine.read("UpdateEmptyCollection"s, selector, documents));
            dump(engine, "UpdateEmptyCollection"s);
            require_true(0u == documents.size());
        };

        section("Update1ByID") = []
        {
            const auto test_file = "./engine_update1_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                document2 = object{{"A"s, 4}, {"D"s, 5}, {"E"s, 6}},
                selector = object{"_id"s, 1ll},
                documents = object{};
            require_true(engine.create("Update1ByID"s, document1).has_value());
            dump(engine, "Update1ByID"s);
            require_true(engine.update("Update1ByID"s, selector, document2).value() > 0);
            dump(engine, "Update1ByID"s);
            require_true(engine.read("Update1ByID"s, selector, documents));
            require_true(1u == documents.size());
            std::clog << json::stringify(documents[0]) << std::endl;
            require_true(documents[0].match(document2));
        };

        section("Update2ByValue") = []
        {
            const auto test_file = "./engine_update2_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                document2 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                document3 = object{{"A"s, 3}, {"B"s, 3}, {"C"s, 4}},
                document4 = object{{"A"s, 4}, {"D"s, 5}, {"E"s, 6}},
                selector = object{},
                documents = object{};
            require_true(engine.create("Update2ByValue"s, document1).has_value());
            require_true(engine.create("Update2ByValue"s, document2).has_value());
            require_true(engine.create("Update2ByValue"s, document3).has_value());
            dump(engine, "Update2ByValue"s);
            require_true(engine.read("Update2ByValue"s, selector, documents));
            require_true(3u == documents.size());
            selector = object{"A"s, 1};
            require_true(engine.update("Update2ByValue"s, selector, document4).value() > 0);
            dump(engine, "Update2ByValue"s);
            selector = object{};
            documents = object{};
            require_true(engine.read("Update2ByValue"s, selector, documents));
            require_true(3u == documents.size());
            require_true(documents[0].match(document4));
            require_false(documents[0].match(document2));
            require_true(documents[1].match(document4));
            require_false(documents[1].match(document2));
        };

        section("Update1ByKey") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                document2 = object{{"A"s, 2}, {"B"s, 2}, {"C"s, 3}},
                document3 = object{{"A"s, 3}, {"B"s, 3}, {"C"s, 4}},
                document4 = object{{"A"s, 1}, {"D"s, 5}, {"E"s, 6}},
                selector = object{},
                documents = object{};
            require_true(engine.create("Update1ByKey"s, document1).has_value());
            require_true(engine.create("Update1ByKey"s, document2).has_value());
            require_true(engine.create("Update1ByKey"s, document3).has_value());
            dump(engine, "Update1ByKey"s);
            require_true(engine.read("Update1ByKey"s, selector, documents));
            require_true(3u == documents.size());
            selector = object{"A"s, 1};
            require_true(engine.update("Update1ByKey"s, selector, document4).value() > 0);
            dump(engine, "Update1ByKey"s);
            selector = object{};
            documents = object{};
            require_true(engine.read("Update1ByKey"s, selector, documents));
            require_true(3 == documents.size());
            require_true(documents[0].match(document4));
            require_true(documents[0].match(document1));
            require_false(documents[1].match(document4));
            require_true(documents[1].match(document2));
            require_false(documents[2].match(document4));
            require_true(documents[2].match(document3));
        };

        section("DestroyEmptyCollection") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto selector = object{"id"s, 1ll},
                documents = object{};
            require_eq(engine.destroy("DestroyEmptyCollection"s, selector, documents).value(), 0u);
            dump(engine, "DestroyEmptyCollection"s);
            require_false(engine.read("DestroyEmptyCollection"s, selector, documents));
            require_true(0 == documents.size());
        };

        section("Destroy1ByID") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                document2 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                document3 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                all = object{},
                documents = object{};
            require_true(engine.create("Destroy1ByID"s, document1).has_value());
            require_true(engine.create("Destroy1ByID"s, document2).has_value());
            require_true(engine.create("Destroy1ByID"s, document3).has_value());
            dump(engine, "Destroy1ByID"s);
            require_true(engine.read("Destroy1ByID"s, all, documents));
            require_true(3u == documents.size());
            xson::integer_type id = documents[1]["_id"s];
            auto selector = object{"_id"s, id};
            documents = object{};
            require_true(engine.destroy("Destroy1ByID"s, selector, documents).value() > 0);
            dump(engine, "Destroy1ByID"s);
            documents = object{};
            require_true(engine.read("Destroy1ByID"s, all, documents));
            require_true(2 == documents.size());
        };

        section("Destroy2ByValue") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                document2 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                document3 = object{{"A"s, 2}, {"B"s, 3}, {"C"s, 4}},
                selector = object{},
                documents = object{};
            require_true(engine.create("Destroy2ByValue"s, document1).has_value());
            require_true(engine.create("Destroy2ByValue"s, document2).has_value());
            require_true(engine.create("Destroy2ByValue"s, document3).has_value());
            dump(engine, "Destroy2ByValue"s);
            require_true(engine.read("Destroy2ByValue"s, selector, documents));
            require_true(3 == documents.size());
            selector = object{"A"s, 1};
            documents = object{};
            require_true(engine.destroy("Destroy2ByValue"s, selector, documents).value() > 0);
            dump(engine, "Destroy2ByValue"s);
            selector = object{};
            documents = object{};
            engine.read("Destroy2ByValue"s, selector, documents);
            require_true(1u == documents.size());
            require_true(documents[0].match(document3));
        };

        section("History") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"A"s, 1}},
                document2 = object{{"A"s, 1}, {"B"s, 2}},
                document3 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                selector = object{"_id"s, 1ll},
                all = object{};
            require_true(engine.create("History"s, document1).has_value());
            dump(engine, "History"s);
            require_true(engine.update("History"s, selector, document2).value() > 0);
            dump(engine, "History"s);
            require_true(engine.update("History"s, selector, document3).value() > 0);
            dump(engine, "History"s);

            auto documents = object{};
            require_true(engine.read("History"s, all, documents));
            require_true(1u == documents.size());

            auto history = object{};
            require_true(engine.history("History"s, selector, history));
            require_true(3u == history.size());

            clog << "Hstory:"s << xson::json::stringify(history) << endl;
        };

        section("HistoryFiltersUnindexedSelector") = []
        {
            // Without a secondary index, view() scans every primary key. history()
            // must still match() the live row or unrelated version chains leak.
            const auto test_file = "./engine_history_unindexed_selector_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            auto ada = object{{"name"s, "Ada"s}, {"role"s, "admin"s}},
                bob = object{{"name"s, "Bob"s}, {"role"s, "user"s}},
                history = object{};
            require_true(engine.create("HistoryFilter"s, ada).has_value());
            require_true(engine.create("HistoryFilter"s, bob).has_value());
            require_true(
                engine.update(
                    "HistoryFilter"s,
                    object{{"_id"s, ada["_id"s]}},
                    object{{"name"s, "Ada"s}, {"role"s, "owner"s}}).value() > 0);

            require_true(engine.history("HistoryFilter"s, object{{"name"s, "Ada"s}}, history));
            require_eq(history.size(), 2u);
            for(const auto& item : history.get<object::array>())
                require_eq(item["name"s].get<string>(), "Ada"s);

            history = object{};
            require_true(engine.history("HistoryFilter"s, object{{"name"s, "Bob"s}}, history));
            require_eq(history.size(), 1u);
            require_eq(history[0]["name"s].get<string>(), "Bob"s);
            require_eq(history[0]["role"s].get<string>(), "user"s);
        };


        section("Create2Collections") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                document2 = object{{"D"s, 4}, {"E"s, 5}, {"F"s, 6}},
                document3 = object{{"A"s, 1}, {"B"s, 2}, {"C"s, 3}},
                document4 = object{{"D"s, 4}, {"E"s, 5}, {"F"s, 6}},
                all = object{},
                documents = object{};
            require_true(engine.create("C1", document1).has_value());
            dump(engine, "C1");
            require_true(engine.create("C1", document2).has_value());
            require_true(engine.create("C1", document3).has_value());
            require_true(engine.create("C2", document4).has_value());
            dump(engine, "C2");
            dump(engine, "C2");
            engine.read("C1", all, documents);
            require_true(3u == documents.size());
            require_true(documents[0].match(document1));
            require_true(documents[1].match(document2));
            require_true(documents[2].match(document3));
            documents = object{};
            engine.read("C2", all, documents);
            require_true(1u == documents.size());
            require_true(documents[0].match(document4));
        };

        section("ReadByIndexedDuplicateKey") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"status"s, "active"s}, {"name"s, "alpha"s}},
                document2 = object{{"status"s, "active"s}, {"name"s, "beta"s}},
                document3 = object{{"status"s, "pending"s}, {"name"s, "gamma"s}},
                selector = object{{"status"s, "active"s}},
                documents = object{};
            require_true(engine.index("ReadByIndexedDuplicateKey"s, {"status"s}).has_value());
            require_true(engine.create("ReadByIndexedDuplicateKey"s, document1).has_value());
            require_true(engine.create("ReadByIndexedDuplicateKey"s, document2).has_value());
            require_true(engine.create("ReadByIndexedDuplicateKey"s, document3).has_value());
            require_true(engine.read("ReadByIndexedDuplicateKey"s, selector, documents));
            require_eq(2u, documents.size());
            require_true(documents[0].match(document1) or documents[0].match(document2));
            require_true(documents[1].match(document1) or documents[1].match(document2));
            require_false(documents[0].match(documents[1]));
        };

        section("ReadCountRangeOnIndexedField") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"age"s, 20ll}, {"name"s, "young"s}},
                document2 = object{{"age"s, 30ll}, {"name"s, "mid"s}},
                document3 = object{{"age"s, 40ll}, {"name"s, "old"s}},
                over_25 = object{{"age"s, object{{"$gt"s, 25ll}}}},
                documents = object{};
            require_true(engine.index("ReadCountRange"s, {"age"s}).has_value());
            require_true(engine.create("ReadCountRange"s, document1).has_value());
            require_true(engine.create("ReadCountRange"s, document2).has_value());
            require_true(engine.create("ReadCountRange"s, document3).has_value());

            require_eq(engine.count("ReadCountRange"s, over_25), 2u);
            require_true(engine.read("ReadCountRange"s, over_25, documents));
            require_eq(documents.get<object::array>().size(), 2u);
        };

        section("ReadOrderByFieldIgnoresIdOrder") = [test_file]
        {
            // Insert so _id order is 30, 10, 20 — field order must not follow _id.
            auto engine = yar::db::engine{test_file};
            auto high = object{{"value"s, 30ll}, {"name"s, "high"s}},
                low = object{{"value"s, 10ll}, {"name"s, "low"s}},
                mid = object{{"value"s, 20ll}, {"name"s, "mid"s}},
                documents = object{};
            require_true(engine.create("OrderByField"s, high).has_value());
            require_true(engine.create("OrderByField"s, low).has_value());
            require_true(engine.create("OrderByField"s, mid).has_value());

            auto asc = object{{"$orderby"s, "value"s}};
            require_true(engine.read("OrderByField"s, asc, documents));
            require_eq(documents.size(), 3u);
            require_eq(static_cast<xson::integer_type>(documents[0]["value"s]), 10);
            require_eq(static_cast<xson::integer_type>(documents[1]["value"s]), 20);
            require_eq(static_cast<xson::integer_type>(documents[2]["value"s]), 30);

            auto desc = object{{"$orderby"s, "value"s}, {"$desc"s, true}};
            documents = object{};
            require_true(engine.read("OrderByField"s, desc, documents));
            require_eq(static_cast<xson::integer_type>(documents[0]["value"s]), 30);
            require_eq(static_cast<xson::integer_type>(documents[1]["value"s]), 20);
            require_eq(static_cast<xson::integer_type>(documents[2]["value"s]), 10);

            auto top_desc = object{{"$orderby"s, "value"s}, {"$desc"s, true}, {"$top"s, 2ll}};
            documents = object{};
            require_true(engine.read("OrderByField"s, top_desc, documents));
            require_eq(documents.size(), 2u);
            require_eq(static_cast<xson::integer_type>(documents[0]["value"s]), 30);
            require_eq(static_cast<xson::integer_type>(documents[1]["value"s]), 20);

            auto skip_asc = object{{"$orderby"s, "value"s}, {"$skip"s, 1ll}};
            documents = object{};
            require_true(engine.read("OrderByField"s, skip_asc, documents));
            require_eq(documents.size(), 2u);
            require_eq(static_cast<xson::integer_type>(documents[0]["value"s]), 20);
            require_eq(static_cast<xson::integer_type>(documents[1]["value"s]), 30);
        };

        section("ReadTopZeroReturnsEmpty") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"name"s, "a"s}},
                document2 = object{{"name"s, "b"s}},
                document3 = object{{"name"s, "c"s}},
                documents = object{};
            require_true(engine.create("TopZero"s, document1).has_value());
            require_true(engine.create("TopZero"s, document2).has_value());
            require_true(engine.create("TopZero"s, document3).has_value());

            auto top_zero = object{{"$top"s, 0ll}};
            require_false(engine.read("TopZero"s, top_zero, documents));
            require_true(documents.is_array());
            require_eq(documents.get<object::array>().size(), 0u);

            // Collection is intact — $top=0 must not dump every row.
            documents = object{};
            require_true(engine.read("TopZero"s, object{}, documents));
            require_eq(documents.get<object::array>().size(), 3u);
        };

        section("DestroyTopZeroDeletesNothing") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"name"s, "a"s}},
                document2 = object{{"name"s, "b"s}},
                documents = object{};
            require_true(engine.create("DestroyTopZero"s, document1).has_value());
            require_true(engine.create("DestroyTopZero"s, document2).has_value());

            auto top_zero = object{{"$top"s, 0ll}};
            require_eq(engine.destroy("DestroyTopZero"s, top_zero, documents).value(), 0u);
            require_eq(documents.get<object::array>().size(), 0u);

            documents = object{};
            require_true(engine.read("DestroyTopZero"s, object{}, documents));
            require_eq(documents.get<object::array>().size(), 2u);
        };

        section("DestroyLargeInt64DoesNotCollapseNeighbors") = [test_file]
        {
            // int64 equality via double made 2^53 and 2^53+1 match, so a
            // destroy/update selector for one value could hit both documents.
            constexpr auto exact = 9007199254740992ll; // 2^53
            constexpr auto next = exact + 1;

            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"serial"s, exact}, {"name"s, "exact"s}};
            auto document2 = object{{"serial"s, next}, {"name"s, "next"s}};
            auto documents = object{};
            require_true(engine.create("LargeInt64Destroy"s, document1).has_value());
            require_true(engine.create("LargeInt64Destroy"s, document2).has_value());

            require_eq(
                engine.destroy("LargeInt64Destroy"s, object{{"serial"s, exact}}, documents).value(),
                1u);
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(documents[0]["name"s].get<string>(), "exact"s);

            documents = object{};
            require_true(engine.read("LargeInt64Destroy"s, object{}, documents));
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(static_cast<xson::integer_type>(documents[0]["serial"s]), next);
            require_eq(documents[0]["name"s].get<string>(), "next"s);
        };

        section("Utf8StringSurvivesRestart") = []
        {
            // FAST string terminator cleared high bits; without escape/unescape,
            // UTF-8 corrupted on disk and failed reopen/validate_and_recover.
            const auto test_file = "./engine_utf8_restart_test.db";
            std::remove(test_file);
            std::remove((std::string{test_file} + ".pid").c_str());

            {
                auto engine = yar::db::engine{test_file};
                auto document = object{
                    {"name"s, "café"s},
                    {"note"s, "Hello 世界 🌍"s}
                };
                require_true(engine.create("Utf8"s, document).has_value());

                auto documents = object{};
                require_true(engine.read("Utf8"s, object{}, documents));
                require_eq(documents.get<object::array>().size(), 1u);
                require_eq(documents[0]["name"s].get<string>(), "café"s);
                require_eq(documents[0]["note"s].get<string>(), "Hello 世界 🌍"s);
            }

            {
                auto engine = yar::db::engine{test_file};
                auto documents = object{};
                require_true(engine.read("Utf8"s, object{}, documents));
                require_eq(documents.get<object::array>().size(), 1u);
                require_eq(documents[0]["name"s].get<string>(), "café"s);
                require_eq(documents[0]["note"s].get<string>(), "Hello 世界 🌍"s);
            }

            std::remove(test_file);
            std::remove((std::string{test_file} + ".pid").c_str());
        };

        section("TypedNumericIndexSurvivesRestart") = []
        {
            const auto test_file = "./engine_typed_index_restart_test.db";
            const auto setup = fixture{test_file};
            {
                auto engine = yar::db::engine{test_file};
                require_true(engine.index("TypedIndexRestart"s, {"value"s}).has_value());
                for(const auto value : {2ll, 9ll, 10ll, 100ll})
                {
                    auto document = object{{"value"s, value}};
                    require_true(engine.create("TypedIndexRestart"s, document).has_value());
                }
            }

            auto engine = yar::db::engine{test_file};
            const auto over_9 = object{{"value"s, object{{"$gt"s, 9ll}}}};
            auto documents = object{};
            require_eq(engine.count("TypedIndexRestart"s, over_9), 2u);
            require_true(engine.read("TypedIndexRestart"s, over_9, documents));
            require_eq(documents.size(), 2u);
        };

        section("ReadCountInSelector") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"status"s, "active"s}},
                document2 = object{{"status"s, "pending"s}},
                document3 = object{{"status"s, "inactive"s}},
                in_map = object{{"0"s, "active"s}, {"1"s, "pending"s}},
                in_selector = object{{"status"s, object{{"$in"s, in_map}}}},
                documents = object{};
            require_true(engine.index("ReadCountIn"s, {"status"s}).has_value());
            require_true(engine.create("ReadCountIn"s, document1).has_value());
            require_true(engine.create("ReadCountIn"s, document2).has_value());
            require_true(engine.create("ReadCountIn"s, document3).has_value());

            require_eq(engine.count("ReadCountIn"s, in_selector), 2u);
            require_true(engine.read("ReadCountIn"s, in_selector, documents));
            require_eq(documents.get<object::array>().size(), 2u);
        };

        section("ReplaceExistingDocument") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto original = object{{"name"s, "before"s}, {"value"s, 1ll}},
                replacement = object{{"name"s, "after"s}, {"value"s, 2ll}},
                selector = object{},
                documents = object{};
            require_true(engine.create("Replace"s, original).has_value());
            selector = object{{"_id"s, original["_id"s]}};
            replacement["_id"s] = original["_id"s];

            require_true(engine.replace("Replace"s, selector, replacement).value() > 0);
            require_true(engine.read("Replace"s, selector, documents));
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(documents[0]["name"s].get<string>(), "after"s);
            require_eq(static_cast<xson::integer_type>(documents[0]["value"s]), 2ll);
        };

        section("ReplacePreservesIdWhenOmitted") = []
        {
            // Replacement bodies without _id used to get a fresh sequence id from
            // index::update, silently moving the resource off its original key.
            const auto test_file = "./engine_replace_omit_id_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            auto original = object{{"name"s, "before"s}},
                replacement = object{{"name"s, "after"s}},
                documents = object{};
            require_true(engine.create("ReplaceOmitId"s, original).has_value());
            const auto id = static_cast<xson::integer_type>(original["_id"s]);
            const auto selector = object{{"_id"s, id}};

            require_true(engine.replace("ReplaceOmitId"s, selector, replacement).value() > 0);
            require_eq(static_cast<xson::integer_type>(replacement["_id"s]), id);
            require_true(engine.read("ReplaceOmitId"s, selector, documents));
            require_eq(documents.size(), 1u);
            require_eq(documents[0]["name"s].get<string>(), "after"s);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), id);
            require_eq(engine.count("ReplaceOmitId"s, object{}), 1u);
        };

        section("ReplaceRejectsDuplicatePrimaryKey") = []
        {
            // replace used to overwrite m_primary_keys[id] and orphan the victim.
            const auto test_file = "./engine_replace_duplicate_id_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            auto first = object{{"name"s, "keep"s}},
                second = object{{"name"s, "victim"s}},
                documents = object{};
            require_true(engine.create("ReplaceDupId"s, first).has_value());
            require_true(engine.create("ReplaceDupId"s, second).has_value());

            auto clobber = object{
                {"_id"s, second["_id"s]},
                {"name"s, "clobber"s}};
            const auto selector = object{{"_id"s, first["_id"s]}};
            const auto result = engine.replace("ReplaceDupId"s, selector, clobber);

            require_false(result.has_value());
            require_true(result.error().code == yar::db::db_error_code::conflict);
            require_true(engine.read("ReplaceDupId"s, object{}, documents));
            require_eq(documents.size(), 2u);
            require_true(engine.read("ReplaceDupId"s, object{{"_id"s, second["_id"s]}}, documents));
            require_eq(documents.size(), 1u);
            require_eq(documents[0]["name"s].get<string>(), "victim"s);
        };

        section("ReplaceRejectsPrimaryKeyMutation") = []
        {
            // Changing _id on replace tombstones the matched row and inserts
            // under a new key — the original id disappears.
            const auto test_file = "./engine_replace_id_mutation_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            auto original = object{{"name"s, "before"s}};
            require_true(engine.create("ReplaceIdMut"s, original).has_value());
            const auto id = static_cast<xson::integer_type>(original["_id"s]);
            const auto selector = object{{"_id"s, id}};

            auto moved = object{{"_id"s, id + 100}, {"name"s, "after"s}};
            const auto result = engine.replace("ReplaceIdMut"s, selector, moved);
            require_false(result.has_value());
            require_eq(result.error().code, yar::db::db_error_code::conflict);

            auto documents = object{};
            require_true(engine.read("ReplaceIdMut"s, selector, documents));
            require_eq(documents.size(), 1u);
            require_eq(documents[0]["name"s].get<string>(), "before"s);
            require_false(engine.read("ReplaceIdMut"s, object{{"_id"s, id + 100}}, documents));
        };

        section("PutCreateHonorsSelectorId") = []
        {
            // put() create used to auto-assign _id when the body omitted it,
            // ignoring selector {"_id": N}. Retries then created duplicates
            // while N stayed empty (MCP replace_document hit this).
            const auto test_file = "./engine_put_selector_id_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            auto document = object{{"name"s, "Ada"s}};
            const auto selector = object{{"_id"s, 42ll}};

            const auto outcome = engine.put("PutSelId"s, selector, document);
            require_true(outcome.has_value());
            require_true(*outcome == yar::db::put_outcome::created);
            require_eq(static_cast<xson::integer_type>(document["_id"s]), 42ll);

            auto documents = object{};
            require_true(engine.read("PutSelId"s, selector, documents));
            require_eq(documents.size(), 1u);
            require_eq(documents[0]["name"s].get<string>(), "Ada"s);

            auto retry = object{{"name"s, "Ada"s}};
            const auto again = engine.put("PutSelId"s, selector, retry);
            require_true(again.has_value());
            require_true(*again == yar::db::put_outcome::replaced);
            require_eq(engine.count("PutSelId"s, object{}), 1u);
        };

        section("PutCreateOverwritesMismatchedBodyId") = []
        {
            // Body _id must not win over the PUT selector identity.
            const auto test_file = "./engine_put_body_id_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            auto document = object{{"_id"s, 99ll}, {"name"s, "Bob"s}};
            const auto selector = object{{"_id"s, 7ll}};

            const auto outcome = engine.put("PutBodyId"s, selector, document);
            require_true(outcome.has_value());
            require_true(*outcome == yar::db::put_outcome::created);
            require_eq(static_cast<xson::integer_type>(document["_id"s]), 7ll);

            auto documents = object{};
            require_true(engine.read("PutBodyId"s, selector, documents));
            require_eq(documents.size(), 1u);
            require_false(engine.read("PutBodyId"s, object{{"_id"s, 99ll}}, documents));
        };

        section("ReplaceRejectsMultiMatchSelector") = []
        {
            // replace appends one successor. A broad selector must not tombstone
            // every match while leaving only a single replacement document.
            const auto test_file = "./engine_replace_multi_match_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            auto first = object{{"name"s, "alpha"s}},
                second = object{{"name"s, "beta"s}},
                documents = object{};
            require_true(engine.create("ReplaceMulti"s, first).has_value());
            require_true(engine.create("ReplaceMulti"s, second).has_value());

            auto replacement = object{{"name"s, "only-one"s}};
            const auto result = engine.replace("ReplaceMulti"s, object{}, replacement);

            require_false(result.has_value());
            require_true(result.error().code == yar::db::db_error_code::conflict);
            require_true(engine.read("ReplaceMulti"s, object{}, documents));
            require_eq(documents.size(), 2u);
            require_true(engine.read("ReplaceMulti"s, object{{"_id"s, first["_id"s]}}, documents));
            require_eq(documents[0]["name"s].get<string>(), "alpha"s);
            require_true(engine.read("ReplaceMulti"s, object{{"_id"s, second["_id"s]}}, documents));
            require_eq(documents[0]["name"s].get<string>(), "beta"s);
        };

        section("ReplacePreservesHistoryChain") = [test_file]
        {
            // create → update → replace must keep a walkable history (not sever
            // previous or mark the prior live record as deleted).
            auto engine = yar::db::engine{test_file};
            auto original = object{{"name"s, "v1"s}, {"value"s, 1ll}},
                patch = object{{"name"s, "v2"s}},
                replacement = object{{"name"s, "v3"s}, {"value"s, 3ll}},
                selector = object{},
                history = object{};
            require_true(engine.create("ReplaceHistory"s, original).has_value());
            selector = object{{"_id"s, original["_id"s]}};
            require_true(engine.update("ReplaceHistory"s, selector, patch).value() > 0);
            replacement["_id"s] = original["_id"s];
            require_true(engine.replace("ReplaceHistory"s, selector, replacement).value() > 0);

            require_true(engine.history("ReplaceHistory"s, selector, history));
            require_eq(history.size(), 3u);
            require_eq(history[0]["name"s].get<string>(), "v3"s);
            require_eq(history[1]["name"s].get<string>(), "v2"s);
            require_eq(history[2]["name"s].get<string>(), "v1"s);
        };

        section("ReindexDiscoversExistingDocuments") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"tag"s, "alpha"s}, {"value"s, 1ll}},
                document2 = object{{"tag"s, "beta"s}, {"value"s, 2ll}},
                selector = object{{"tag"s, "alpha"s}},
                documents = object{};
            require_true(engine.create("Reindex"s, document1).has_value());
            require_true(engine.create("Reindex"s, document2).has_value());
            require_true(engine.index("Reindex"s, {"tag"s}).has_value());
            require_true(engine.reindex().has_value());

            require_true(engine.read("Reindex"s, selector, documents));
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(documents[0]["value"s], xson::integer_type{1});
        };

        section("IndexPopulatesExistingDocumentsWithoutReindex") = []
        {
            // index() used to publish empty secondary maps and rely on a later
            // reindex(). Concurrent readers (and a failed reindex) then saw
            // false-empty results for selectors on the new key.
            const auto test_file = "./engine_index_populate_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"tag"s, "alpha"s}, {"value"s, 1ll}},
                document2 = object{{"tag"s, "beta"s}, {"value"s, 2ll}},
                selector = object{{"tag"s, "alpha"s}},
                documents = object{};
            require_true(engine.create("IndexPopulate"s, document1).has_value());
            require_true(engine.create("IndexPopulate"s, document2).has_value());
            require_true(engine.index("IndexPopulate"s, {"tag"s}).has_value());

            require_true(engine.read("IndexPopulate"s, selector, documents));
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(documents[0]["value"s], xson::integer_type{1});
        };

        section("NestedSecondaryIndexDoesNotBrickRestart") = []
        {
            // Indexing an object/array field used to throw bad_variant_access from
            // make_secondary_key after the create flush — and again in populate_indexes
            // on reopen, leaving the database unopenable.
            const auto test_file = "./engine_nested_secondary_restart.db";
            std::remove(test_file);
            std::remove((std::string{test_file} + ".pid").c_str());

            {
                auto engine = yar::db::engine{test_file};
                auto nested = object{
                    {"address"s, object{{"city"s, "NYC"s}}},
                    {"name"s, "nested"s}
                };
                auto primitive = object{{"address"s, "plain"s}, {"name"s, "flat"s}};
                require_true(engine.create("NestedIdx"s, nested).has_value());
                require_true(engine.index("NestedIdx"s, {"address"s}).has_value());
                require_true(engine.reindex().has_value());
                require_true(engine.create("NestedIdx"s, primitive).has_value());

                auto by_plain = object{{"address"s, "plain"s}};
                auto documents = object{};
                require_true(engine.read("NestedIdx"s, by_plain, documents));
                require_eq(documents.size(), 1u);
                require_eq(documents[0]["name"s].get<string>(), "flat"s);
            }

            {
                auto engine = yar::db::engine{test_file};
                auto all = object{};
                auto documents = object{};
                require_true(engine.read("NestedIdx"s, all, documents));
                require_eq(documents.size(), 2u);

                auto by_plain = object{{"address"s, "plain"s}};
                documents = object{};
                require_true(engine.read("NestedIdx"s, by_plain, documents));
                require_eq(documents.size(), 1u);
            }

            std::remove(test_file);
            std::remove((std::string{test_file} + ".pid").c_str());
        };

        section("NestedPathReadWorksWhenParentObjectIsIndexed") = []
        {
            // Customer/Country selectors must not choose the empty Customer
            // secondary index when Customer values are nested objects.
            const auto test_file = "./engine_nested_path_indexed_parent.db";
            std::remove(test_file);
            std::remove((std::string{test_file} + ".pid").c_str());

            auto engine = yar::db::engine{test_file};
            auto usa = object{
                {"Customer"s, object{{"Country"s, "USA"s}, {"Name"s, "Acme"s}}}
            };
            auto uk = object{
                {"Customer"s, object{{"Country"s, "UK"s}, {"Name"s, "Beta"s}}}
            };
            require_true(engine.create("NestedPathIdx"s, usa).has_value());
            require_true(engine.create("NestedPathIdx"s, uk).has_value());
            require_true(engine.index("NestedPathIdx"s, {"Customer"s}).has_value());

            auto by_usa = object{{"Customer"s, object{{"Country"s, "USA"s}}}};
            auto documents = object{};
            require_true(engine.read("NestedPathIdx"s, by_usa, documents));
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(documents[0]["Customer"s]["Name"s].get<string>(), "Acme"s);
            require_eq(engine.count("NestedPathIdx"s, by_usa), 1u);

            std::remove(test_file);
            std::remove((std::string{test_file} + ".pid").c_str());
        };

        section("IndexOnlyCount") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"status"s, "active"s}, {"name"s, "alpha"s}},
                document2 = object{{"status"s, "active"s}, {"name"s, "beta"s}},
                document3 = object{{"status"s, "pending"s}, {"name"s, "gamma"s}},
                active = object{{"status"s, "active"s}},
                not_deleted = object{{"status"s, object{{"$ne"s, "deleted"s}}}},
                documents = object{};
            require_true(engine.index("IndexOnlyCount"s, {"status"s}).has_value());
            require_true(engine.create("IndexOnlyCount"s, document1).has_value());
            require_true(engine.create("IndexOnlyCount"s, document2).has_value());
            require_true(engine.create("IndexOnlyCount"s, document3).has_value());

            require_eq(engine.count("IndexOnlyCount"s, object{}), 3u);
            require_eq(engine.count("IndexOnlyCount"s, active), 2u);

            require_true(engine.read("IndexOnlyCount"s, active, documents));
            require_eq(engine.count("IndexOnlyCount"s, active), documents.get<object::array>().size());

            require_eq(engine.count("IndexOnlyCount"s, not_deleted), 3u);
        };

        section("UpsertCreateReturnsCreatedDocument") = []
        {
            const auto test_file = "./engine_upsert_create_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            auto document = object{{"name"s, "created"s}},
                documents = object{};

            const auto result = engine.upsert("UpsertCreate"s, object{{"_id"s, 42ll}}, document, documents);

            require_eq(result.value(), 1u);
            require_eq(documents.size(), 1u);
            require_eq(static_cast<xson::integer_type>(document["_id"s]), 42ll);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), 42ll);
            require_true(documents[0].match(document));
            require_true(engine.read("UpsertCreate"s, object{{"_id"s, 42ll}}, documents));
            require_eq(documents.size(), 1u);
            require_eq(documents[0]["name"s].get<string>(), "created"s);

            // Idempotent retry must update the same row, not mint another id.
            auto retry = object{{"name"s, "updated"s}};
            documents = object{};
            require_eq(engine.upsert("UpsertCreate"s, object{{"_id"s, 42ll}}, retry, documents).value(), 1u);
            require_eq(engine.count("UpsertCreate"s, object{}), 1u);
            require_true(engine.read("UpsertCreate"s, object{{"_id"s, 42ll}}, documents));
            require_eq(documents.size(), 1u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), 42ll);
            require_eq(documents[0]["name"s].get<string>(), "updated"s);
        };

        section("Create2Keys") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto document1 = object{{"A"s, 1}, {"B"s, 4}, {"C"s, 3}},
                document2 = object{{"A"s, 2}, {"B"s, 5}, {"C"s, 3}},
                document3 = object{{"A"s, 3}, {"B"s, 6}, {"C"s, 3}},
                selector = object{{"id"s, 1ll}},
                documents = object{};
            require_true(engine.index("Create2Keys", {"A", "B", "Z"}).has_value());
            require_true(engine.upsert("Create2Keys", document1, document1).has_value());
            require_true(engine.upsert("Create2Keys", document2, document2).has_value());
            require_true(engine.upsert("Create2Keys", document3, document3).has_value());
            dump(engine, "Create2Keys");
            require_true(engine.destroy("Create2Keys", selector, documents).has_value());
            dump(engine, "Create2Keys");
            require_true(engine.index("Create2Keys", {"D", "1", "2"}).has_value());
            require_true(engine.reindex().has_value());
        };

        section("ConcurrentReadersObserveStableCount") = []
        {
            const auto test_file = "./engine_concurrent_read_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            constexpr auto collection = "ConcurrentRead"s;
            for(auto i = 0; i < 10; ++i)
            {
                auto document = object{{"value"s, i}};
                require_true(engine.create(collection, document).has_value());
            }

            auto failures = std::atomic<int>{0};
            auto threads = std::vector<std::jthread>{};
            threads.reserve(8);
            for(auto t = 0; t < 8; ++t)
            {
                threads.emplace_back([&engine, &failures]
                {
                    for(auto i = 0; i < 50; ++i)
                    {
                        if(engine.count("ConcurrentRead"s, object{}) != 10u)
                            ++failures;
                    }
                });
            }
            threads.clear();
            require_eq(failures.load(), 0);
        };

        section("ReadRevisionMatchesReturnedBodyUnderConcurrentReplace") = []
        {
            // Separate read() + metadata_position() can observe body from v1 and
            // position from v2. Atomic read(..., revision) must keep them aligned
            // so If-Match cannot be minted for a body the client never saw.
            const auto test_file = "./engine_revision_toctou_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            constexpr auto collection = "RevisionToctou"s;

            auto seed = object{{"value"s, 0ll}};
            auto create_revision = yar::db::document_revision{};
            require_true(engine.create(collection, seed, &create_revision).has_value());
            require_true(create_revision.position.has_value());
            const auto id = static_cast<xson::integer_type>(seed["_id"s]);
            const auto selector = object{{"_id"s, id}};

            auto mismatches = std::atomic<int>{0};
            auto stop = std::atomic<bool>{false};
            auto writer = std::jthread{[&]
            {
                auto next = 1ll;
                while(not stop.load(std::memory_order_relaxed))
                {
                    auto replacement = object{{"_id"s, id}, {"value"s, next}};
                    if(engine.replace(collection, selector, replacement).has_value())
                        ++next;
                }
            }};

            for(auto i = 0; i < 400; ++i)
            {
                auto documents = object{};
                auto revision = yar::db::document_revision{};
                require_true(engine.read(collection, selector, documents, revision));
                require_true(revision.position.has_value());
                require_false(documents.get<object::array>().empty());
                const auto returned_value =
                    static_cast<xson::integer_type>(documents[0]["value"s]);

                using xson::fson::operator >>;
                auto storage = std::ifstream{test_file, std::ios::binary};
                require_true(storage.is_open());
                storage.seekg(*revision.position, storage.beg);
                auto metadata = yar::db::metadata{};
                auto on_disk = object{};
                storage >> metadata >> on_disk;
                require_false(storage.fail());
                if(static_cast<xson::integer_type>(on_disk["value"s]) != returned_value)
                    ++mismatches;
            }

            stop.store(true, std::memory_order_relaxed);
            writer.join();
            require_eq(mismatches.load(), 0);
        };

        section("WriteRevisionMatchesCreatedAndReplacedPositions") = []
        {
            const auto test_file = "./engine_write_revision_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            constexpr auto collection = "WriteRevision"s;

            auto document = object{{"name"s, "alpha"s}};
            auto created_revision = yar::db::document_revision{};
            require_true(engine.create(collection, document, &created_revision).has_value());
            require_true(created_revision.position.has_value());
            require_true(created_revision.timestamp.has_value());
            const auto id = static_cast<xson::integer_type>(document["_id"s]);
            const auto selector = object{{"_id"s, id}};
            require_eq(*created_revision.position, *engine.metadata_position(collection, selector));

            auto replacement = object{{"_id"s, id}, {"name"s, "beta"s}};
            auto replaced_revision = yar::db::document_revision{};
            require_true(
                engine.replace(collection, selector, replacement, {}, &replaced_revision).has_value());
            require_true(replaced_revision.position.has_value());
            require_true(*replaced_revision.position != *created_revision.position);
            require_eq(*replaced_revision.position, *engine.metadata_position(collection, selector));

            auto documents = object{};
            auto updated_revision = yar::db::document_revision{};
            auto updates = object{{"name"s, "gamma"s}};
            require_true(
                engine.update(
                    collection, selector, updates, documents, {}, &updated_revision).has_value());
            require_true(updated_revision.position.has_value());
            require_eq(*updated_revision.position, *engine.metadata_position(collection, selector));
            require_eq(static_cast<string>(documents[0]["name"s]), "gamma"s);
        };

        section("WritePreconditionRejectsStalePosition") = []
        {
            const auto test_file = "./engine_precondition_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            constexpr auto collection = "Precondition"s;
            auto document = object{{"name"s, "alpha"s}};
            require_true(engine.create(collection, document).has_value());
            auto position = engine.metadata_position(collection, object{});
            require_true(position.has_value());

            auto stale = yar::db::write_preconditions{};
            stale.if_match_position = *position - 1;
            auto updated = object{{"name"s, "beta"s}};
            auto result = engine.replace(collection, object{}, updated, stale);
            require_false(result.has_value());
            require_eq(result.error().code, yar::db::db_error_code::precondition_failed);
        };

        section("ReadEtagNamesTheVersionOfEachRow") = []
        {
            const auto test_file = "./engine_read_etag_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            constexpr auto collection = "ReadEtag"s;
            require_true(engine.index(collection, {"status"s}).has_value());
            auto alpha = object{{"status"s, "open"s}, {"name"s, "alpha"s}};
            auto alpha_revision = yar::db::document_revision{};
            require_true(engine.create(collection, alpha, &alpha_revision).has_value());
            auto beta = object{{"status"s, "open"s}, {"name"s, "beta"s}};
            auto beta_revision = yar::db::document_revision{};
            require_true(engine.create(collection, beta, &beta_revision).has_value());
            auto gamma = object{{"status"s, "done"s}, {"name"s, "gamma"s}};
            require_true(engine.create(collection, gamma).has_value());
            const auto tag_of = [](const object& documents, const string& name)
            {
                for(const auto& row : documents.get<object::array>())
                    if(static_cast<string>(row["name"s]) == name)
                        return static_cast<string>(row["@odata.etag"s]);
                return ""s;
            };

            auto documents = object{};
            require_true(engine.read(collection, object{{"status"s, "open"s}, {"$etag"s, true}}, documents));
            require_eq(documents.size(), 2u);
            require_eq(tag_of(documents, "alpha"s), yar::db::entity_tag(*alpha_revision.position));
            require_eq(tag_of(documents, "beta"s), yar::db::entity_tag(*beta_revision.position));

            documents = object{};
            require_true(engine.read(collection, object{{"$orderby"s, "name"s}, {"$desc"s, true}, {"$etag"s, true}}, documents));
            require_eq(documents.size(), 3u);
            require_eq(static_cast<string>(documents[0]["name"s]), "gamma"s);
            require_eq(static_cast<string>(documents[2]["@odata.etag"s]), yar::db::entity_tag(*alpha_revision.position));

            auto updated = object{};
            auto updated_revision = yar::db::document_revision{};
            require_true(engine.update(collection, object{{"_id"s, alpha["_id"s]}}, object{{"status"s, "done"s}}, updated, {}, &updated_revision).has_value());
            documents = object{};
            require_true(engine.read(collection, object{{"status"s, "done"s}, {"$etag"s, true}}, documents));
            require_eq(tag_of(documents, "alpha"s), yar::db::entity_tag(*updated_revision.position));

            documents = object{};
            require_true(engine.read(collection, object{{"status"s, "done"s}}, documents));
            require_false(documents[0].has("@odata.etag"s));
        };

        section("CreateRejectsDuplicateId") = []
        {
            const auto test_file = "./engine_duplicate_id_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            constexpr auto collection = "DuplicateId"s;

            auto original = object{{"name"s, "alice"s}};
            require_true(engine.create(collection, original).has_value());
            const auto id = static_cast<xson::integer_type>(original["_id"s]);

            auto duplicate = object{{"_id"s, id}, {"name"s, "eve"s}};
            auto result = engine.create(collection, duplicate);
            require_false(result.has_value());
            require_eq(result.error().code, yar::db::db_error_code::conflict);

            auto documents = object{};
            require_true(engine.read(collection, object{{"_id"s, id}}, documents));
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(static_cast<string>(documents[0]["name"s]), "alice"s);
        };

        section("CreateAllowsPreservedIdWhenAbsent") = []
        {
            const auto test_file = "./engine_preserved_id_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            constexpr auto collection = "PreservedId"s;

            auto document = object{{"_id"s, 42ll}, {"name"s, "imported"s}};
            require_true(engine.create(collection, document).has_value());

            auto documents = object{};
            require_true(engine.read(collection, object{{"_id"s, 42ll}}, documents));
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(static_cast<string>(documents[0]["name"s]), "imported"s);
        };

        section("UpdateRejectsMutableId") = []
        {
            const auto test_file = "./engine_immutable_id_test.db";
            const auto setup = fixture{test_file};
            auto engine = yar::db::engine{test_file};
            constexpr auto collection = "ImmutableId"s;

            auto document = object{{"name"s, "alice"s}};
            require_true(engine.create(collection, document).has_value());
            const auto id = static_cast<xson::integer_type>(document["_id"s]);

            auto updates = object{{"_id"s, id + 1}, {"name"s, "mutated"s}};
            auto documents = object{};
            auto result = engine.update(collection, object{{"_id"s, id}}, updates, documents);
            require_false(result.has_value());
            require_eq(result.error().code, yar::db::db_error_code::conflict);

            documents = object{};
            require_true(engine.read(collection, object{{"_id"s, id}}, documents));
            require_eq(static_cast<string>(documents[0]["name"s]), "alice"s);
            require_false(engine.read(collection, object{{"_id"s, id + 1}}, documents));
        };

        section("DualLiveCrashRecoverySupersedesStalePreImage") = []
        {
            // Update appends a successor then tombstones the prior row. A crash
            // between those steps leaves two status=created records for one _id.
            // Reopen must serve only the later version and drop stale secondary
            // hits (and heal the prior status so yarexport cannot resurrect it).
            const auto test_file = "./engine_dual_live_recovery_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "DualLive"s;
            const auto prior = [&]
            {
                auto engine = yar::db::engine{test_file};
                require_true(engine.index(collection, {"name"s}).has_value());
                auto document = object{{"name"s, "alice"s}};
                require_true(engine.create(collection, document).has_value());
                const auto id = static_cast<xson::integer_type>(document["_id"s]);
                const auto selector = object{{"_id"s, id}};
                const auto position = engine.metadata_position(collection, selector);
                require_true(position.has_value());

                auto updates = object{{"name"s, "bob"s}};
                require_true(engine.update(collection, selector, updates).has_value());
                return std::pair{*position, id};
            }();

            {
                auto storage = std::fstream{
                    test_file,
                    std::ios::out | std::ios::in | std::ios::binary};
                require_true(storage.is_open());
                storage.seekp(prior.first, storage.beg);
                storage << yar::db::metadata{yar::db::metadata::created};
                require_false(storage.fail());
                storage.flush();
            }

            {
                auto reopened = yar::db::engine{test_file};
                auto by_id = object{};
                require_true(reopened.read(collection, object{{"_id"s, prior.second}}, by_id));
                require_eq(by_id.size(), 1u);
                require_eq(static_cast<string>(by_id[0]["name"s]), "bob"s);

                auto stale = object{};
                require_false(reopened.read(collection, object{{"name"s, "alice"s}}, stale));

                auto current = object{};
                require_true(reopened.read(collection, object{{"name"s, "bob"s}}, current));
                require_eq(current.size(), 1u);
            }

            // Second open must still see one live row after on-disk status heal.
            auto again = yar::db::engine{test_file};
            auto all = object{};
            require_true(again.read(collection, object{}, all));
            require_eq(all.size(), 1u);
            require_eq(static_cast<string>(all[0]["name"s]), "bob"s);
        };

        section("DualLiveYarexportLiveOmitsStalePreImage") = []
        {
            // Same crash window as DualLiveCrashRecovery, but export --live
            // without a prior engine reopen. Raw status=created scanning would
            // emit both alice and bob; engine-backed --live must emit only bob.
            const auto test_file = "./engine_dual_live_yarexport_test.db";
            const auto export_file = "./engine_dual_live_yarexport_test.live.jsonl";
            const auto setup = fixture{test_file};
            filesystem::remove(export_file);

            constexpr auto collection = "DualLiveExport"s;
            const auto prior_position = [&]
            {
                auto engine = yar::db::engine{test_file};
                require_true(engine.index(collection, {"name"s}).has_value());
                auto document = object{{"name"s, "alice"s}};
                require_true(engine.create(collection, document).has_value());
                const auto id = static_cast<xson::integer_type>(document["_id"s]);
                const auto selector = object{{"_id"s, id}};
                const auto position = engine.metadata_position(collection, selector);
                require_true(position.has_value());

                auto updates = object{{"name"s, "bob"s}};
                require_true(engine.update(collection, selector, updates).has_value());
                return *position;
            }();

            {
                auto storage = std::fstream{
                    test_file,
                    std::ios::out | std::ios::in | std::ios::binary};
                require_true(storage.is_open());
                storage.seekp(prior_position, storage.beg);
                storage << yar::db::metadata{yar::db::metadata::created};
                require_false(storage.fail());
                storage.flush();
            }

            // Confirm the crash window is still dual-live on disk before export.
            {
                using xson::fson::operator >>;
                auto created = 0;
                auto storage = std::ifstream{test_file, std::ios::binary};
                require_true(storage.is_open());
                while(storage.peek() != std::char_traits<char>::eof())
                {
                    auto metadata = yar::db::metadata{};
                    auto document = object{};
                    storage >> metadata >> document;
                    if(not storage)
                        break;
                    if(metadata.collection == collection
                        and metadata.status == yar::db::metadata::created)
                        ++created;
                }
                require_eq(created, 2);
            }

            auto yarexport_bin = optional<string>{};
            if(const auto* env = getenv("YAREXPORT_BIN"); env != nullptr and *env != '\0')
                yarexport_bin = string{env};
            else
            {
                for(const auto candidate : {
                        "./build-linux-debug/bin/yarexport"sv,
                        "./build-darwin-debug/bin/yarexport"sv,
                        "./build-linux-release/bin/yarexport"sv,
                        "./build-darwin-release/bin/yarexport"sv})
                {
                    error_code ec{};
                    if(filesystem::exists(candidate, ec))
                    {
                        yarexport_bin = string{candidate};
                        break;
                    }
                }
            }
            require_true(yarexport_bin.has_value());

            const auto command =
                *yarexport_bin
                + " --file="s + test_file
                + " --live > "s + export_file;
            require_eq(std::system(command.c_str()), 0);

            auto live_rows = 0;
            auto saw_bob = false;
            auto saw_alice = false;
            auto input = std::ifstream{export_file};
            require_true(input.is_open());
            for(auto line = string{}; std::getline(input, line);)
            {
                if(line.empty())
                    continue;
                const auto row = json::parse(line);
                require_true(row.has("collection"s));
                require_true(row.has("document"s));
                if(static_cast<string>(row["collection"s]) != collection)
                    continue;
                ++live_rows;
                const auto name = static_cast<string>(row["document"s]["name"s]);
                if(name == "bob"s)
                    saw_bob = true;
                if(name == "alice"s)
                    saw_alice = true;
            }

            require_eq(live_rows, 1);
            require_true(saw_bob);
            require_false(saw_alice);
            filesystem::remove(export_file);
        };
    };

    test_case("atomic group commits or discards, [yardb]") = []
    {
        section("Group create update and delete survive reopen") = []
        {
            const auto test_file = "./engine_group_commit_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "groupitems"s;

            auto prior_position = std::int64_t{0};
            auto prior_id = xson::integer_type{0};
            {
                auto engine = yar::db::engine{test_file};
                require_true(engine.index(collection, {"name"s}).has_value());
                auto alice = object{{"name"s, "alice"s}};
                require_true(engine.create(collection, alice).has_value());
                prior_id = static_cast<xson::integer_type>(alice["_id"s]);
                const auto position = engine.metadata_position(collection, object{{"_id"s, prior_id}});
                require_true(position.has_value());
                prior_position = *position;

                auto requests = std::vector<yar::db::batch_request>{};
                auto create_carol = yar::db::batch_request{};
                create_carol.method = yar::db::batch_method::create;
                create_carol.collection = collection;
                create_carol.body = object{{"name"s, "carol"s}};
                requests.push_back(std::move(create_carol));

                auto patch_alice = yar::db::batch_request{};
                patch_alice.method = yar::db::batch_method::update;
                patch_alice.collection = collection;
                patch_alice.id = prior_id;
                patch_alice.body = object{{"name"s, "bob"s}};
                patch_alice.preconditions.write.if_match_position = prior_position;
                requests.push_back(std::move(patch_alice));

                auto remove_extra = yar::db::batch_request{};
                remove_extra.method = yar::db::batch_method::create;
                remove_extra.collection = collection;
                remove_extra.body = object{{"_id"s, 40}, {"name"s, "temp"s}};
                requests.push_back(std::move(remove_extra));

                auto drop_temp = yar::db::batch_request{};
                drop_temp.method = yar::db::batch_method::destroy;
                drop_temp.collection = collection;
                drop_temp.id = 40;
                requests.push_back(std::move(drop_temp));

                const auto applied = engine.apply_group(requests);
                require_true(applied.has_value());
                require_eq(applied->size(), 4u);
                require_eq((*applied)[0].effect, yar::db::batch_effect::created);
                require_eq((*applied)[1].effect, yar::db::batch_effect::updated);
                require_true((*applied)[0].revision.position.has_value());
                require_true((*applied)[1].revision.position.has_value());
                require_true(*(*applied)[1].revision.position != prior_position);
                require_false((*applied)[3].revision.position.has_value());

                auto by_name = object{};
                require_true(engine.read(collection, object{{"name"s, "bob"s}}, by_name));
                require_eq(by_name.size(), 1u);
                require_false(engine.read(collection, object{{"name"s, "alice"s}}, by_name));
                require_true(engine.read(collection, object{{"name"s, "carol"s}}, by_name));
                require_false(engine.read(collection, object{{"_id"s, 40}}, by_name));
                const auto names = engine.collections();
                require_true(std::ranges::find(names, "_batch"s) == names.end());
            }

            auto reopened = yar::db::engine{test_file};
            auto bob = object{};
            require_true(reopened.read(collection, object{{"name"s, "bob"s}}, bob));
            require_eq(static_cast<string>(bob[0]["name"s]), "bob"s);
            auto alice = object{};
            require_false(reopened.read(collection, object{{"name"s, "alice"s}}, alice));
            auto carol = object{};
            require_true(reopened.read(collection, object{{"name"s, "carol"s}}, carol));
            auto temp = object{};
            require_false(reopened.read(collection, object{{"_id"s, 40}}, temp));
            require_true(reopened.read(collection, object{{"_id"s, prior_id}}, bob));
            require_eq(static_cast<string>(bob[0]["name"s]), "bob"s);
        };

        section("In-group patch sees the create") = []
        {
            const auto test_file = "./engine_group_overlay_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "overlayitems"s;
            auto engine = yar::db::engine{test_file};

            auto requests = std::vector<yar::db::batch_request>{};
            auto created = yar::db::batch_request{};
            created.method = yar::db::batch_method::create;
            created.collection = collection;
            created.body = object{{"_id"s, 7}, {"name"s, "ada"s}};
            requests.push_back(std::move(created));

            auto patched = yar::db::batch_request{};
            patched.method = yar::db::batch_method::update;
            patched.collection = collection;
            patched.id = 7;
            patched.body = object{{"name"s, "grace"s}};
            requests.push_back(std::move(patched));

            const auto applied = engine.apply_group(requests);
            require_true(applied.has_value());
            require_eq((*applied)[1].effect, yar::db::batch_effect::updated);

            auto documents = object{};
            require_true(engine.read(collection, object{}, documents));
            require_eq(documents.size(), 1u);
            require_eq(static_cast<string>(documents[0]["name"s]), "grace"s);
        };

        section("Precondition failure applies nothing") = []
        {
            const auto test_file = "./engine_group_precondition_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "preitems"s;
            auto engine = yar::db::engine{test_file};
            auto alice = object{{"name"s, "alice"s}};
            require_true(engine.create(collection, alice).has_value());
            const auto id = static_cast<xson::integer_type>(alice["_id"s]);
            const auto position = engine.metadata_position(collection, object{{"_id"s, id}});
            require_true(position.has_value());
            const auto size_before = std::filesystem::file_size(test_file);

            auto requests = std::vector<yar::db::batch_request>{};
            auto created = yar::db::batch_request{};
            created.method = yar::db::batch_method::create;
            created.collection = collection;
            created.body = object{{"name"s, "bob"s}};
            requests.push_back(std::move(created));

            auto patched = yar::db::batch_request{};
            patched.method = yar::db::batch_method::update;
            patched.collection = collection;
            patched.id = id;
            patched.body = object{{"name"s, "carol"s}};
            patched.preconditions.write.if_match_position = *position + 1;
            requests.push_back(std::move(patched));

            const auto applied = engine.apply_group(requests);
            require_false(applied.has_value());
            require_eq(applied.error().code, yar::db::db_error_code::precondition_failed);
            require_true(applied.error().request_index.has_value());
            require_eq(*applied.error().request_index, 1u);

            require_eq(std::filesystem::file_size(test_file), size_before);
            auto documents = object{};
            require_true(engine.read(collection, object{{"_id"s, id}}, documents));
            require_eq(static_cast<string>(documents[0]["name"s]), "alice"s);
            auto bob = object{};
            require_false(engine.read(collection, object{{"name"s, "bob"s}}, bob));
        };

        section("Reopen discards a group without its commit record") = []
        {
            const auto test_file = "./engine_group_crash_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "crashitems"s;
            const auto size_before = [&]
            {
                auto engine = yar::db::engine{test_file};
                auto alice = object{{"name"s, "alice"s}};
                require_true(engine.create(collection, alice).has_value());
                return std::filesystem::file_size(test_file);
            }();

            {
                using xson::fson::operator <<;
                auto storage = std::fstream{test_file, std::ios::in | std::ios::out | std::ios::binary};
                require_true(storage.is_open());
                storage.seekp(0, std::ios::end);
                auto begin = yar::db::metadata{yar::db::metadata::group_begin};
                begin.collection = "_batch"s;
                auto marker = object{};
                storage << begin << marker;
                auto document_metadata = yar::db::metadata{collection};
                auto bob = object{{"_id"s, 99}, {"name"s, "bob"s}};
                storage << document_metadata << bob;
                storage.flush();
                require_false(storage.fail());
            }

            {
                auto reopened = yar::db::engine{test_file};
                require_eq(std::filesystem::file_size(test_file), size_before);
                auto bob = object{};
                require_false(reopened.read(collection, object{{"_id"s, 99}}, bob));
                auto alice = object{};
                require_true(reopened.read(collection, object{{"name"s, "alice"s}}, alice));
                auto next = object{{"name"s, "cara"s}};
                require_true(reopened.create(collection, next).has_value());
                require_eq(static_cast<xson::integer_type>(next["_id"s]), 2);
            }
        };

        section("Reopen finishes tombstones named by the commit record") = []
        {
            const auto test_file = "./engine_group_tombstone_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "tombitems"s;
            const auto prior = [&]
            {
                auto engine = yar::db::engine{test_file};
                auto alice = object{{"name"s, "alice"s}};
                require_true(engine.create(collection, alice).has_value());
                const auto id = static_cast<xson::integer_type>(alice["_id"s]);
                const auto position = engine.metadata_position(collection, object{{"_id"s, id}});
                require_true(position.has_value());

                auto requests = std::vector<yar::db::batch_request>{};
                auto drop = yar::db::batch_request{};
                drop.method = yar::db::batch_method::destroy;
                drop.collection = collection;
                drop.id = id;
                requests.push_back(std::move(drop));
                require_true(engine.apply_group(requests).has_value());
                auto gone = object{};
                require_false(engine.read(collection, object{{"_id"s, id}}, gone));
                return std::pair{*position, id};
            }();

            {
                auto storage = std::fstream{test_file, std::ios::in | std::ios::out | std::ios::binary};
                require_true(storage.is_open());
                storage.seekp(prior.first, storage.beg);
                storage << yar::db::metadata{yar::db::metadata::created};
                require_false(storage.fail());
                storage.flush();
            }

            auto reopened = yar::db::engine{test_file};
            auto documents = object{};
            require_false(reopened.read(collection, object{{"_id"s, prior.second}}, documents));
        };
    };

    test_case("unique secondary index rejects duplicates, [yardb]") = []
    {
        section("Create update replace and delete honor a unique key") = []
        {
            const auto test_file = "./engine_unique_crud_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "orders"s;
            auto engine = yar::db::engine{test_file};
            require_true(engine.index(collection, {"UID"s}, {"UID"s}).has_value());
            require_true(std::ranges::contains(engine.unique_keys(collection), "UID"s));

            auto first = object{{"UID"s, "aaa"s}};
            require_true(engine.create(collection, first).has_value());
            const auto first_id = static_cast<xson::integer_type>(first["_id"s]);

            auto duplicate = object{{"UID"s, "aaa"s}};
            const auto rejected = engine.create(collection, duplicate);
            require_false(rejected.has_value());
            require_eq(rejected.error().code, yar::db::db_error_code::conflict);
            require_eq(rejected.error().message, "Unique value for UID already exists"s);
            require_true(rejected.error().conflict_id.has_value());
            require_eq(*rejected.error().conflict_id, first_id);

            auto second = object{{"UID"s, "bbb"s}};
            require_true(engine.create(collection, second).has_value());
            const auto second_id = static_cast<xson::integer_type>(second["_id"s]);

            auto note = object{{"note"s, "kept"s}};
            require_true(engine.update(collection, object{{"_id"s, first_id}}, note).has_value());
            auto kept = object{};
            require_true(engine.read(collection, object{{"_id"s, first_id}}, kept));
            require_eq(static_cast<string>(kept[0]["UID"s]), "aaa"s);

            auto stolen = object{{"UID"s, "bbb"s}};
            const auto updated = engine.update(collection, object{{"_id"s, first_id}}, stolen);
            require_false(updated.has_value());
            require_eq(*updated.error().conflict_id, second_id);
            require_true(engine.read(collection, object{{"UID"s, "aaa"s}}, kept));

            auto replacement = object{{"UID"s, "bbb"s}, {"note"s, "nope"s}};
            const auto replaced = engine.replace(collection, object{{"_id"s, first_id}}, replacement);
            require_false(replaced.has_value());
            require_eq(*replaced.error().conflict_id, second_id);

            auto moved = object{{"UID"s, "ccc"s}};
            require_true(engine.update(collection, object{{"_id"s, first_id}}, moved).has_value());
            auto reused = object{{"UID"s, "aaa"s}};
            require_true(engine.create(collection, reused).has_value());

            require_true(engine.destroy(collection, object{{"_id"s, second_id}}).has_value());
            auto after_delete = object{{"UID"s, "bbb"s}};
            require_true(engine.create(collection, after_delete).has_value());

            auto missing_a = object{{"name"s, "a"s}};
            auto missing_b = object{{"name"s, "b"s}};
            require_true(engine.create(collection, missing_a).has_value());
            require_true(engine.create(collection, missing_b).has_value());

            auto as_number = object{{"UID"s, 1ll}};
            auto as_text = object{{"UID"s, "1"s}};
            require_true(engine.create(collection, as_number).has_value());
            require_true(engine.create(collection, as_text).has_value());

            auto nested = json::parse(R"({"UID":{"part":"x"}})");
            const auto object_value = engine.create(collection, nested);
            require_false(object_value.has_value());
            require_eq(object_value.error().message, "Unique field UID must be a primitive"s);

            constexpr auto other = "trades"s;
            require_true(engine.index(other, {"UID"s}, {"UID"s}).has_value());
            auto same = object{{"UID"s, "ccc"s}};
            require_true(engine.create(other, same).has_value());
        };

        section("Reopen and reindex keep the constraint") = []
        {
            const auto test_file = "./engine_unique_reopen_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "reopenorders"s;
            {
                auto engine = yar::db::engine{test_file};
                require_true(engine.index(collection, {"UID"s}, {"UID"s}).has_value());
                require_true(engine.reindex().has_value());
                auto doc = object{{"UID"s, "abc"s}};
                require_true(engine.create(collection, doc).has_value());
            }

            auto reopened = yar::db::engine{test_file};
            require_true(std::ranges::contains(reopened.unique_keys(collection), "UID"s));
            auto duplicate = object{{"UID"s, "abc"s}};
            const auto rejected = reopened.create(collection, duplicate);
            require_false(rejected.has_value());
            require_eq(*rejected.error().conflict_id, 1);
        };

        section("Declaring unique over duplicates changes nothing") = []
        {
            const auto test_file = "./engine_unique_declare_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "dupes"s;
            auto engine = yar::db::engine{test_file};
            auto first = object{{"UID"s, "same"s}};
            auto second = object{{"UID"s, "same"s}};
            require_true(engine.create(collection, first).has_value());
            require_true(engine.create(collection, second).has_value());

            const auto indexed = engine.index(collection, {"UID"s}, {"UID"s});
            require_false(indexed.has_value());
            require_eq(indexed.error().code, yar::db::db_error_code::conflict);
            require_eq(indexed.error().message, "Unique field UID already has duplicate values"s);
            require_eq(*indexed.error().conflict_id, static_cast<xson::integer_type>(first["_id"s]));
            require_true(engine.indexed_keys(collection).empty());
            require_true(engine.unique_keys(collection).empty());

            auto still = object{};
            require_true(engine.read(collection, object{{"UID"s, "same"s}}, still));
            require_eq(still.size(), 2u);

            const auto missing_key = engine.index(collection, {"name"s}, {"UID"s});
            require_false(missing_key.has_value());
            require_eq(missing_key.error().message, "Unique field UID is not an index key"s);
        };

        section("A group rolls back when a unique value collides") = []
        {
            const auto test_file = "./engine_unique_group_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "grouporders"s;
            auto engine = yar::db::engine{test_file};
            require_true(engine.index(collection, {"UID"s}, {"UID"s}).has_value());

            auto requests = std::vector<yar::db::batch_request>{};
            for(const auto& uid : {"a"s, "b"s, "a"s})
            {
                auto create = yar::db::batch_request{};
                create.method = yar::db::batch_method::create;
                create.collection = collection;
                create.body = object{{"UID"s, uid}};
                requests.push_back(std::move(create));
            }

            const auto applied = engine.apply_group(requests);
            require_false(applied.has_value());
            require_eq(*applied.error().request_index, 2u);
            require_eq(*applied.error().conflict_id, 1);
            auto documents = object{};
            require_false(engine.read(collection, object{}, documents));
            require_eq(documents.size(), 0u);

            auto existing = object{{"UID"s, "live"s}};
            require_true(engine.create(collection, existing).has_value());
            const auto existing_id = static_cast<xson::integer_type>(existing["_id"s]);

            auto follow = std::vector<yar::db::batch_request>{};
            auto again = yar::db::batch_request{};
            again.method = yar::db::batch_method::create;
            again.collection = collection;
            again.body = object{{"UID"s, "live"s}};
            follow.push_back(std::move(again));
            const auto blocked = engine.apply_group(follow);
            require_false(blocked.has_value());
            require_eq(*blocked.error().request_index, 0u);
            require_eq(*blocked.error().conflict_id, existing_id);
            require_true(engine.read(collection, object{{"UID"s, "live"s}}, documents));
            require_eq(documents.size(), 1u);
        };

        section("A compound unique key rejects a duplicate tuple") = []
        {
            const auto test_file = "./engine_unique_compound_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "bindings"s;
            auto engine = yar::db::engine{test_file};
            require_true(engine.index(collection, {"service+type"s}, {"service+type"s}).has_value());

            auto first = object{{"service"s, "pay"s}, {"type"s, "card"s}};
            require_true(engine.create(collection, first).has_value());
            const auto first_id = static_cast<xson::integer_type>(first["_id"s]);

            auto duplicate = object{{"service"s, "pay"s}, {"type"s, "card"s}};
            const auto rejected = engine.create(collection, duplicate);
            require_false(rejected.has_value());
            require_eq(rejected.error().code, yar::db::db_error_code::conflict);
            require_eq(rejected.error().message, "Unique value for service+type already exists"s);
            require_eq(*rejected.error().conflict_id, first_id);

            auto other = object{{"service"s, "pay"s}, {"type"s, "cash"s}};
            require_true(engine.create(collection, other).has_value());
            const auto other_id = static_cast<xson::integer_type>(other["_id"s]);

            auto note = object{{"note"s, "kept"s}};
            require_true(engine.update(collection, object{{"_id"s, first_id}}, note).has_value());
            auto kept = object{};
            require_true(engine.read(collection, object{{"_id"s, first_id}}, kept));
            require_eq(static_cast<string>(kept[0]["service"s]), "pay"s);
            require_eq(static_cast<string>(kept[0]["type"s]), "card"s);

            auto stolen = object{{"type"s, "cash"s}};
            const auto updated = engine.update(collection, object{{"_id"s, first_id}}, stolen);
            require_false(updated.has_value());
            require_eq(*updated.error().conflict_id, other_id);

            auto replacement = object{{"service"s, "pay"s}, {"type"s, "cash"s}};
            const auto replaced = engine.replace(collection, object{{"_id"s, first_id}}, replacement);
            require_false(replaced.has_value());
            require_eq(*replaced.error().conflict_id, other_id);

            require_true(engine.destroy(collection, object{{"_id"s, other_id}}).has_value());
            auto reused = object{{"service"s, "pay"s}, {"type"s, "cash"s}};
            require_true(engine.create(collection, reused).has_value());

            auto missing_a = object{{"service"s, "pay"s}};
            auto missing_b = object{{"service"s, "pay"s}};
            require_true(engine.create(collection, missing_a).has_value());
            require_true(engine.create(collection, missing_b).has_value());

            auto null_part = object{{"type"s, "wire"s}};
            null_part["service"s] = nullptr;
            auto null_again = object{{"type"s, "wire"s}};
            null_again["service"s] = nullptr;
            require_true(engine.create(collection, null_part).has_value());
            require_true(engine.create(collection, null_again).has_value());

            auto nested = json::parse(R"({"service":{"id":"x"},"type":"card"})");
            const auto object_value = engine.create(collection, nested);
            require_false(object_value.has_value());
            require_eq(object_value.error().message, "Unique field service+type must be a primitive"s);

            auto requests = std::vector<yar::db::batch_request>{};
            for(const auto& type : {"sepa"s, "sepa"s})
            {
                auto create = yar::db::batch_request{};
                create.method = yar::db::batch_method::create;
                create.collection = collection;
                create.body = object{{"service"s, "pay"s}, {"type"s, type}};
                requests.push_back(std::move(create));
            }
            const auto applied = engine.apply_group(requests);
            require_false(applied.has_value());
            require_eq(*applied.error().request_index, 1u);
            auto documents = object{};
            require_false(engine.read(collection, object{{"type"s, "sepa"s}}, documents));
        };

        section("Distinct int64 values stay distinct on a compound unique key") = []
        {
            const auto test_file = "./engine_unique_compound_int64_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "snowflakes"s;
            auto engine = yar::db::engine{test_file};
            require_true(engine.index(collection, {"tenant+id"s}, {"tenant+id"s}).has_value());

            // 2^53 and 2^53+1 are different int64s and the same double.
            constexpr auto high = xson::integer_type{9007199254740993};
            constexpr auto low = xson::integer_type{9007199254740992};
            auto first = object{{"tenant"s, "acme"s}};
            first["id"s] = high;
            require_true(engine.create(collection, first).has_value());
            const auto first_id = static_cast<xson::integer_type>(first["_id"s]);

            auto neighbor = object{{"tenant"s, "acme"s}};
            neighbor["id"s] = low;
            require_true(engine.create(collection, neighbor).has_value());

            auto again = object{{"tenant"s, "acme"s}};
            again["id"s] = high;
            const auto rejected = engine.create(collection, again);
            require_false(rejected.has_value());
            require_eq(rejected.error().code, yar::db::db_error_code::conflict);
            require_eq(*rejected.error().conflict_id, first_id);

            auto as_int = object{{"tenant"s, "whole"s}};
            as_int["id"s] = xson::integer_type{1};
            require_true(engine.create(collection, as_int).has_value());
            auto as_double = object{{"tenant"s, "whole"s}};
            as_double["id"s] = xson::number_type{1.0};
            const auto same_number = engine.create(collection, as_double);
            require_false(same_number.has_value());
            require_eq(same_number.error().code, yar::db::db_error_code::conflict);

            // 2^63 is not an int64. It must not be cast, and it is not int64 min.
            auto huge = object{{"tenant"s, "edge"s}};
            huge["id"s] = xson::number_type{9223372036854775808.0};
            require_true(engine.create(collection, huge).has_value());
            auto lowest = object{{"tenant"s, "edge"s}};
            lowest["id"s] = std::numeric_limits<xson::integer_type>::min();
            require_true(engine.create(collection, lowest).has_value());
        };

        section("Null parts do not block a compound unique declaration") = []
        {
            const auto test_file = "./engine_unique_compound_null_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "bindings"s;
            auto engine = yar::db::engine{test_file};
            require_true(engine.index(collection, {"service+type"s}, {}).has_value());

            auto first = object{{"type"s, "wire"s}};
            first["service"s] = nullptr;
            auto second = object{{"type"s, "wire"s}};
            second["service"s] = nullptr;
            require_true(engine.create(collection, first).has_value());
            require_true(engine.create(collection, second).has_value());

            const auto declared = engine.index(collection, {}, {"service+type"s});
            require_true(declared.has_value());

            auto kept = object{{"service"s, "pay"s}, {"type"s, "wire"s}};
            require_true(engine.create(collection, kept).has_value());
            auto duplicate = object{{"service"s, "pay"s}, {"type"s, "wire"s}};
            const auto rejected = engine.create(collection, duplicate);
            require_false(rejected.has_value());
            require_eq(rejected.error().code, yar::db::db_error_code::conflict);

            const auto added = engine.index(collection, {"region"s}, {});
            require_true(added.has_value());
            require_true(std::ranges::contains(engine.indexed_keys(collection), "region"s));
            auto documents = object{};
            require_true(engine.read(collection, object{{"type"s, "wire"s}}, documents));
            require_eq(documents.size(), 3u);
        };
    };

    test_case("skiptoken resumes after the last row, [yardb]") = []
    {
        const auto test_file = "./engine_skiptoken_test.db";
        const auto setup = fixture{test_file};

        section("Primary key resume omits the token row") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto first = object{{"name"s, "a"s}},
                second = object{{"name"s, "b"s}},
                third = object{{"name"s, "c"s}},
                documents = object{};
            require_true(engine.create("SkipTokenId"s, first).has_value());
            require_true(engine.create("SkipTokenId"s, second).has_value());
            require_true(engine.create("SkipTokenId"s, third).has_value());

            auto first_page = object{{"$top"s, 1ll}};
            require_true(engine.read("SkipTokenId"s, first_page, documents));
            require_eq(documents.size(), 1u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), static_cast<xson::integer_type>(first["_id"s]));

            auto resumed = object{{"$after_id"s, first["_id"s]}};
            documents = object{};
            require_true(engine.read("SkipTokenId"s, resumed, documents));
            require_eq(documents.size(), 2u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), static_cast<xson::integer_type>(second["_id"s]));
            require_eq(static_cast<xson::integer_type>(documents[1]["_id"s]), static_cast<xson::integer_type>(third["_id"s]));
        };

        section("Descending primary resume walks toward smaller ids") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto first = object{{"name"s, "a"s}},
                second = object{{"name"s, "b"s}},
                third = object{{"name"s, "c"s}},
                documents = object{};
            require_true(engine.create("SkipTokenDesc"s, first).has_value());
            require_true(engine.create("SkipTokenDesc"s, second).has_value());
            require_true(engine.create("SkipTokenDesc"s, third).has_value());

            auto resumed = object{{"$desc"s, true}, {"$after_id"s, third["_id"s]}, {"$top"s, 1ll}};
            require_true(engine.read("SkipTokenDesc"s, resumed, documents));
            require_eq(documents.size(), 1u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), static_cast<xson::integer_type>(second["_id"s]));
        };

        section("Ordered resume omits rows that sort before the token") = [test_file]
        {
            auto engine = yar::db::engine{test_file};
            auto high = object{{"value"s, 30ll}},
                low = object{{"value"s, 10ll}},
                mid = object{{"value"s, 20ll}},
                earlier = object{{"value"s, 5ll}},
                tied = object{{"value"s, 10ll}},
                documents = object{};
            require_true(engine.create("SkipTokenOrder"s, high).has_value());
            require_true(engine.create("SkipTokenOrder"s, low).has_value());
            require_true(engine.create("SkipTokenOrder"s, mid).has_value());
            require_true(engine.create("SkipTokenOrder"s, earlier).has_value());
            require_true(engine.create("SkipTokenOrder"s, tied).has_value());

            auto values = object{object::array{}};
            auto cursor_value = object{};
            cursor_value = 10ll;
            values += std::move(cursor_value);
            auto cursor_id = object{};
            cursor_id = low["_id"s];
            values += std::move(cursor_id);
            auto selector = object{{"$orderby"s, "value"s}, {"$after"s, std::move(values)}};
            require_true(engine.read("SkipTokenOrder"s, selector, documents));
            require_eq(documents.size(), 3u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), static_cast<xson::integer_type>(tied["_id"s]));
            require_eq(static_cast<xson::integer_type>(documents[1]["_id"s]), static_cast<xson::integer_type>(mid["_id"s]));
            require_eq(static_cast<xson::integer_type>(documents[2]["_id"s]), static_cast<xson::integer_type>(high["_id"s]));
        };

        section("A non-integer _id bound still resumes after the cursor") = [test_file]
        {
            // `$filter=_id gt 1.5` is a double bound. The primary span stays the
            // whole map, and resume used to leave that bound alone, so the next
            // page repeated the first rows.
            auto engine = yar::db::engine{test_file};
            constexpr auto collection = "SkipTokenDouble"s;
            auto ids = std::vector<xson::integer_type>{};
            for(auto n = 0; n < 4; ++n)
            {
                auto document = object{{"n"s, n}};
                require_true(engine.create(collection, document).has_value());
                ids.push_back(static_cast<xson::integer_type>(document["_id"s]));
            }

            auto lower = object{{"$top"s, 2ll}, {"$after_id"s, ids[1]}};
            lower["_id"s] = object{{"$gt"s, 1.5}};
            auto documents = object{};
            require_true(engine.read(collection, lower, documents));
            require_eq(documents.size(), 2u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), ids[2]);
            require_eq(static_cast<xson::integer_type>(documents[1]["_id"s]), ids[3]);

            auto at_least = object{{"$top"s, 2ll}, {"$after_id"s, ids[1]}};
            at_least["_id"s] = object{{"$gte"s, 1.0}};
            documents = object{};
            require_true(engine.read(collection, at_least, documents));
            require_eq(documents.size(), 2u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), ids[2]);
            require_eq(static_cast<xson::integer_type>(documents[1]["_id"s]), ids[3]);

            auto upper = object{{"$desc"s, true}, {"$top"s, 2ll}, {"$after_id"s, ids[2]}};
            upper["_id"s] = object{{"$lt"s, 10.5}};
            documents = object{};
            require_true(engine.read(collection, upper, documents));
            require_eq(documents.size(), 2u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), ids[1]);
            require_eq(static_cast<xson::integer_type>(documents[1]["_id"s]), ids[0]);

            auto upper_inclusive = object{{"$desc"s, true}, {"$top"s, 2ll}, {"$after_id"s, ids[2]}};
            upper_inclusive["_id"s] = object{{"$lte"s, 10.5}};
            documents = object{};
            require_true(engine.read(collection, upper_inclusive, documents));
            require_eq(documents.size(), 2u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), ids[1]);
            require_eq(static_cast<xson::integer_type>(documents[1]["_id"s]), ids[0]);
        };

        section("A non-integer _id equality still resumes after an earlier cursor") = [test_file]
        {
            // `_id eq 2.0` is a double. resume_primary_key used to replace any
            // non-integer equality with an empty span, so a later page whose
            // cursor was an earlier id never returned the match. An or-filter
            // page does that: one branch supplies the cursor, the equality
            // branch is the next row.
            auto engine = yar::db::engine{test_file};
            constexpr auto collection = "SkipTokenDoubleEq"s;
            auto ids = std::vector<xson::integer_type>{};
            for(auto n = 0; n < 4; ++n)
            {
                auto document = object{{"n"s, n}};
                require_true(engine.create(collection, document).has_value());
                ids.push_back(static_cast<xson::integer_type>(document["_id"s]));
            }

            const auto as_double = [](xson::integer_type id)
            {
                return static_cast<xson::number_type>(id);
            };

            auto later = object{{"$top"s, 1ll}, {"$after_id"s, ids[0]}};
            later["_id"s] = as_double(ids[2]);
            auto documents = object{};
            require_true(engine.read(collection, later, documents));
            require_eq(documents.size(), 1u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), ids[2]);

            auto eq_later = object{{"$top"s, 1ll}, {"$after_id"s, ids[0]}};
            eq_later["_id"s] = object{{"$eq"s, as_double(ids[2])}};
            documents = object{};
            require_true(engine.read(collection, eq_later, documents));
            require_eq(documents.size(), 1u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), ids[2]);

            auto already = object{{"$top"s, 1ll}, {"$after_id"s, ids[2]}};
            already["_id"s] = as_double(ids[2]);
            documents = object{};
            require_false(engine.read(collection, already, documents));
            require_eq(documents.size(), 0u);

            auto descending = object{{"$desc"s, true}, {"$top"s, 1ll}, {"$after_id"s, ids[3]}};
            descending["_id"s] = as_double(ids[1]);
            documents = object{};
            require_true(engine.read(collection, descending, documents));
            require_eq(documents.size(), 1u);
            require_eq(static_cast<xson::integer_type>(documents[0]["_id"s]), ids[1]);

            auto descending_done = object{{"$desc"s, true}, {"$top"s, 1ll}, {"$after_id"s, ids[1]}};
            descending_done["_id"s] = as_double(ids[1]);
            documents = object{};
            require_false(engine.read(collection, descending_done, documents));
            require_eq(documents.size(), 0u);

            auto unmatched = object{{"$top"s, 1ll}, {"$after_id"s, ids[0]}};
            unmatched["_id"s] = xson::number_type{0.5};
            documents = object{};
            require_false(engine.read(collection, unmatched, documents));
            require_eq(documents.size(), 0u);
        };
    };

    test_case("an indexed filter reads in _id order, [yardb]") = []
    {
        const auto test_file = "./engine_indexed_order_test.db";
        const auto setup = fixture{test_file};

        // Rows 1 and 4 are edited after they are stored, and the index is
        // declared after that. OPEN is 1, 2, 4 and 5.
        const auto seed = [](yar::db::engine& engine, const std::string& collection)
        {
            for(auto n = 1ll; n <= 6; ++n)
            {
                auto document = object{{"status"s, n % 3 == 0 ? "DONE"s : "OPEN"s}, {"n"s, n}};
                require_true(engine.create(collection, document).has_value());
            }
            require_true(engine.update(collection, object{{"_id"s, 1ll}}, object{{"n"s, 10ll}}).has_value());
            require_true(engine.update(collection, object{{"_id"s, 4ll}}, object{{"n"s, 40ll}}).has_value());
            require_true(engine.index(collection, {"status"s}).has_value());
        };

        const auto ids_of = [](const object& documents)
        {
            auto ids = std::vector<xson::integer_type>{};
            for(const auto& document : documents.get<object::array>())
                ids.push_back(static_cast<xson::integer_type>(document["_id"s]));
            return ids;
        };

        section("Cursor pages see each matching row once") = [test_file, seed, ids_of]
        {
            auto engine = yar::db::engine{test_file};
            seed(engine, "CursorPages"s);
            require_true(engine.update("CursorPages"s, object{{"_id"s, 2ll}}, object{{"n"s, 20ll}}).has_value());

            const auto page_after = [](xson::integer_type cursor)
            {
                return object{{"status"s, "OPEN"s}, {"_id"s, object{{"$gt"s, cursor}}}, {"$orderby"s, "_id"s}, {"$top"s, 2ll}};
            };
            auto seen = std::vector<xson::integer_type>{};
            auto cursor = xson::integer_type{0};
            auto documents = object{};
            while(engine.read("CursorPages"s, page_after(cursor), documents))
            {
                const auto page = ids_of(documents);
                seen.insert(seen.end(), page.begin(), page.end());
                cursor = page.back();
            }
            require_container_eq(seen, std::vector<xson::integer_type>{1, 2, 4, 5});
        };

        section("A descending _id order streams from the highest match") = [test_file, seed, ids_of]
        {
            auto engine = yar::db::engine{test_file};
            seed(engine, "DescendingOrder"s);
            auto orderby = object{object::array{}};
            orderby += object{{"field"s, "_id"s}, {"descending"s, true}};
            const auto selector = object{{"status"s, "OPEN"s}, {"$orderby"s, std::move(orderby)}, {"$top"s, 3ll}};
            auto documents = object{};
            require_true(engine.read("DescendingOrder"s, selector, documents));
            require_container_eq(ids_of(documents), std::vector<xson::integer_type>{5, 4, 2});
        };

        section("$desc reverses a filtered page") = [test_file, seed, ids_of]
        {
            auto engine = yar::db::engine{test_file};
            seed(engine, "DescendingPage"s);
            const auto selector = object{{"status"s, "OPEN"s}, {"$desc"s, true}, {"$top"s, 2ll}};
            auto documents = object{};
            require_true(engine.read("DescendingPage"s, selector, documents));
            require_container_eq(ids_of(documents), std::vector<xson::integer_type>{5, 4});
        };

        section("An $orderby=_id keyset resumes after its _id") = [test_file, seed, ids_of]
        {
            auto engine = yar::db::engine{test_file};
            seed(engine, "IdKeyset"s);
            auto values = object{object::array{}};
            auto sort_value = object{};
            sort_value = 2ll;
            values += std::move(sort_value);
            auto cursor = object{};
            cursor = 2ll;
            values += std::move(cursor);
            const auto selector = object{{"status"s, "OPEN"s}, {"$orderby"s, "_id"s}, {"$after"s, std::move(values)}, {"$top"s, 1ll}};
            auto documents = object{};
            require_true(engine.read("IdKeyset"s, selector, documents));
            require_container_eq(ids_of(documents), std::vector<xson::integer_type>{4});
        };
    };

    test_case("unique secondary inserts stay flat as the collection grows, [yardb]") = []
    {
        const auto test_file = "./engine_unique_insert_scale_test.db";
        const auto setup = fixture{test_file};
        constexpr auto collection = "scale"s;
        constexpr auto total = 4000;

        {
            auto engine = yar::db::engine{test_file};
            require_true(engine.index(collection, {"UID"s}, {"UID"s}).has_value());

            auto block = std::chrono::steady_clock::now();
            for(auto i = 0; i < total; ++i)
            {
                auto document = object{{"UID"s, std::to_string(i)}};
                require_true(engine.create(collection, document).has_value());
                if((i + 1) % 1000 != 0)
                    continue;

                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - block).count();
                const auto line = std::format(
                    "unique secondary inserts {} {} ms this thousand", i + 1, ms);
                std::clog << line << '\n';
                succeed(line);
                require_eq(engine.count(collection, object{}), static_cast<std::size_t>(i + 1));
                block = std::chrono::steady_clock::now();
            }

            auto documents = object{};
            require_true(engine.read(collection, object{{"UID"s, "0"s}}, documents));
            require_eq(documents.size(), 1u);
            documents = object{};
            require_true(engine.read(collection, object{{"UID"s, "3999"s}}, documents));
            require_eq(documents.size(), 1u);

            auto duplicate = object{{"UID"s, "2000"s}};
            const auto rejected = engine.create(collection, duplicate);
            require_false(rejected.has_value());
            require_eq(rejected.error().code, yar::db::db_error_code::conflict);
            require_eq(engine.count(collection, object{}), static_cast<std::size_t>(total));
        }

        auto reopened = yar::db::engine{test_file};
        require_eq(reopened.count(collection, object{}), static_cast<std::size_t>(total));
        auto documents = object{};
        require_true(reopened.read(collection, object{{"UID"s, "3999"s}}, documents));
        require_eq(documents.size(), 1u);
    };

    test_case("appended delete records and delta cursor, [yardb]") = []
    {
        section("Destroy appends a delete record and leaves earlier bytes") = []
        {
            const auto test_file = "./engine_append_delete_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "notes"s;
            auto prefix = ""s;
            auto id = xson::integer_type{0};
            {
                auto engine = yar::db::engine{test_file};
                require_true(engine.index(collection, {"name"s}, {"name"s}).has_value());
                auto doc = object{{"name"s, "ada"s}};
                require_true(engine.create(collection, doc).has_value());
                id = doc["_id"s];
                const auto size_after_create = std::filesystem::file_size(test_file);
                prefix.resize(static_cast<std::size_t>(size_after_create));
                auto before = std::ifstream{test_file, std::ios::binary};
                before.read(prefix.data(), static_cast<std::streamsize>(prefix.size()));
                require_true(static_cast<bool>(before));

                require_true(engine.destroy(collection, object{{"_id"s, id}}).has_value());
                auto live = object{};
                require_false(engine.read(collection, object{}, live));
                require_true(std::filesystem::file_size(test_file) > size_after_create);

                auto kept = ""s;
                kept.resize(prefix.size());
                auto after = std::ifstream{test_file, std::ios::binary};
                after.read(kept.data(), static_cast<std::streamsize>(kept.size()));
                require_eq(kept, prefix);

                const auto feed = engine.delta(collection, 0);
                require_true(feed.has_value());
                require_eq(feed->changes.size(), 2u);
                require_false(feed->changes[0].removed);
                require_eq(static_cast<string>(feed->changes[0].document["name"s]), "ada"s);
                require_true(feed->changes[1].removed);
                require_eq(static_cast<xson::integer_type>(feed->changes[1].document["_id"s]), id);

                const auto again = engine.delta(collection, feed->token);
                require_true(again.has_value());
                require_true(again->changes.empty());
                require_eq(again->token, feed->token);

                const auto unknown = engine.delta(collection, 1);
                require_false(unknown.has_value());
                require_eq(unknown.error().code, yar::db::db_error_code::invalid_argument);

                auto next = object{{"name"s, "bea"s}};
                require_true(engine.create(collection, next).has_value());
                const auto third = engine.delta(collection, feed->token);
                require_true(third.has_value());
                require_eq(third->changes.size(), 1u);
                require_false(third->changes[0].removed);
                require_eq(static_cast<string>(third->changes[0].document["name"s]), "bea"s);
            }

            auto saw_delete = false;
            auto saw_created = false;
            {
                using xson::fson::operator >>;
                auto storage = std::ifstream{test_file, std::ios::binary};
                while(storage.peek() != std::char_traits<char>::eof())
                {
                    auto metadata = yar::db::metadata{};
                    auto document = object{};
                    storage >> metadata >> document;
                    require_true(static_cast<bool>(storage));
                    if(metadata.collection == collection
                        and metadata.status == yar::db::metadata::created
                        and document.has("name"s)
                        and static_cast<string>(document["name"s]) == "ada"s)
                        saw_created = true;
                    if(metadata.status == yar::db::metadata::deleted)
                    {
                        saw_delete = true;
                        require_eq(metadata.collection, collection);
                        require_eq(static_cast<xson::integer_type>(document["_id"s]), id);
                        require_false(document.has("name"s));
                    }
                }
            }
            require_true(saw_created);
            require_true(saw_delete);

            auto reopened = yar::db::engine{test_file};
            auto hidden = object{};
            require_false(reopened.read(collection, object{{"_id"s, id}}, hidden));
            require_false(reopened.read(collection, object{{"name"s, "ada"s}}, hidden));
            auto again = object{{"name"s, "ada"s}};
            require_true(reopened.create(collection, again).has_value());
            require_true(reopened.reindex().has_value());
            auto visible = object{};
            require_true(reopened.read(collection, object{{"name"s, "ada"s}}, visible));
            require_eq(visible.size(), 1u);
        };

        section("Delta since a token sees an update and a delete") = []
        {
            const auto test_file = "./engine_delta_since_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "feed"s;
            auto engine = yar::db::engine{test_file};
            auto first = object{{"name"s, "v1"s}};
            require_true(engine.create(collection, first).has_value());
            const auto id = static_cast<xson::integer_type>(first["_id"s]);
            const auto start = engine.delta(collection, 0);
            require_true(start.has_value());
            require_eq(start->changes.size(), 1u);

            require_true(engine.update(
                collection,
                object{{"_id"s, id}},
                object{{"name"s, "v2"s}}).has_value());
            require_true(engine.destroy(collection, object{{"_id"s, id}}).has_value());

            const auto feed = engine.delta(collection, start->token);
            require_true(feed.has_value());
            require_eq(feed->changes.size(), 2u);
            require_false(feed->changes[0].removed);
            require_eq(static_cast<string>(feed->changes[0].document["name"s]), "v2"s);
            require_eq(static_cast<xson::integer_type>(feed->changes[0].document["_id"s]), id);
            require_true(feed->changes[1].removed);
            require_eq(static_cast<xson::integer_type>(feed->changes[1].document["_id"s]), id);

            const auto from_start = engine.delta(collection, 0);
            require_true(from_start.has_value());
            require_eq(from_start->changes.size(), 2u);
            require_eq(static_cast<string>(from_start->changes[0].document["name"s]), "v2"s);
            require_true(from_start->changes[1].removed);

            auto live = object{};
            require_false(engine.read(collection, object{}, live));
            const auto past_end = engine.delta(collection, feed->token + 1);
            require_false(past_end.has_value());
            require_eq(past_end.error().code, yar::db::db_error_code::invalid_argument);
        };

        section("Group delete appends a record and does not rewrite the document") = []
        {
            const auto test_file = "./engine_group_append_delete_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "grouped"s;
            auto id = xson::integer_type{0};
            auto prefix = ""s;
            {
                auto engine = yar::db::engine{test_file};
                auto alice = object{{"name"s, "alice"s}};
                require_true(engine.create(collection, alice).has_value());
                id = alice["_id"s];
                const auto size_after_create = std::filesystem::file_size(test_file);
                prefix.resize(static_cast<std::size_t>(size_after_create));
                auto before = std::ifstream{test_file, std::ios::binary};
                before.read(prefix.data(), static_cast<std::streamsize>(prefix.size()));

                auto requests = std::vector<yar::db::batch_request>{};
                auto drop = yar::db::batch_request{};
                drop.method = yar::db::batch_method::destroy;
                drop.collection = collection;
                drop.id = id;
                requests.push_back(std::move(drop));
                require_true(engine.apply_group(requests).has_value());

                auto kept = ""s;
                kept.resize(prefix.size());
                auto after = std::ifstream{test_file, std::ios::binary};
                after.read(kept.data(), static_cast<std::streamsize>(kept.size()));
                require_eq(kept, prefix);

                auto gone = object{};
                require_false(engine.read(collection, object{{"_id"s, id}}, gone));
            }

            auto saw_delete = false;
            {
                using xson::fson::operator >>;
                auto storage = std::ifstream{test_file, std::ios::binary};
                while(storage.peek() != std::char_traits<char>::eof())
                {
                    auto metadata = yar::db::metadata{};
                    auto document = object{};
                    storage >> metadata >> document;
                    require_true(static_cast<bool>(storage));
                    if(metadata.collection == collection and metadata.status == yar::db::metadata::created)
                        require_eq(static_cast<string>(document["name"s]), "alice"s);
                    if(metadata.status == yar::db::metadata::deleted)
                    {
                        saw_delete = true;
                        require_eq(metadata.collection, collection);
                        require_eq(static_cast<xson::integer_type>(document["_id"s]), id);
                    }
                }
            }
            require_true(saw_delete);

            auto reopened = yar::db::engine{test_file};
            auto gone = object{};
            require_false(reopened.read(collection, object{{"_id"s, id}}, gone));
        };

        section("Group delete then recreate does not append a trailing delete") = []
        {
            const auto test_file = "./engine_group_delete_recreate_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "revive"s;
            auto post_id = xson::integer_type{0};
            auto put_id = xson::integer_type{0};
            auto dropped_id = xson::integer_type{0};
            {
                auto engine = yar::db::engine{test_file};
                auto post = object{{"name"s, "old-post"s}};
                auto put = object{{"name"s, "old-put"s}};
                auto dropped = object{{"name"s, "gone"s}};
                require_true(engine.create(collection, post).has_value());
                require_true(engine.create(collection, put).has_value());
                require_true(engine.create(collection, dropped).has_value());
                post_id = post["_id"s];
                put_id = put["_id"s];
                dropped_id = dropped["_id"s];

                auto requests = std::vector<yar::db::batch_request>{};
                auto drop_post = yar::db::batch_request{};
                drop_post.method = yar::db::batch_method::destroy;
                drop_post.collection = collection;
                drop_post.id = post_id;
                requests.push_back(std::move(drop_post));

                auto recreated = yar::db::batch_request{};
                recreated.method = yar::db::batch_method::create;
                recreated.collection = collection;
                recreated.body = object{{"_id"s, post_id}, {"name"s, "new-post"s}};
                requests.push_back(std::move(recreated));

                auto drop_put = yar::db::batch_request{};
                drop_put.method = yar::db::batch_method::destroy;
                drop_put.collection = collection;
                drop_put.id = put_id;
                requests.push_back(std::move(drop_put));

                auto upserted = yar::db::batch_request{};
                upserted.method = yar::db::batch_method::replace;
                upserted.collection = collection;
                upserted.id = put_id;
                upserted.body = object{{"name"s, "new-put"s}};
                requests.push_back(std::move(upserted));

                auto drop_only = yar::db::batch_request{};
                drop_only.method = yar::db::batch_method::destroy;
                drop_only.collection = collection;
                drop_only.id = dropped_id;
                requests.push_back(std::move(drop_only));

                require_true(engine.apply_group(requests).has_value());

                auto post_docs = object{};
                require_true(engine.read(collection, object{{"_id"s, post_id}}, post_docs));
                require_eq(static_cast<string>(post_docs[0]["name"s]), "new-post"s);
                auto put_docs = object{};
                require_true(engine.read(collection, object{{"_id"s, put_id}}, put_docs));
                require_eq(static_cast<string>(put_docs[0]["name"s]), "new-put"s);
                auto gone = object{};
                require_false(engine.read(collection, object{{"_id"s, dropped_id}}, gone));

                const auto feed = engine.delta(collection, 0);
                require_true(feed.has_value());
                auto removed_post = false;
                auto removed_put = false;
                auto removed_dropped = false;
                auto saw_old_post = false;
                auto saw_old_put = false;
                auto saw_new_post = false;
                auto saw_new_put = false;
                for(const auto& change : feed->changes)
                {
                    if(change.removed)
                    {
                        const auto id = static_cast<xson::integer_type>(change.document["_id"s]);
                        if(id == post_id)
                            removed_post = true;
                        if(id == put_id)
                            removed_put = true;
                        if(id == dropped_id)
                            removed_dropped = true;
                        continue;
                    }
                    const auto name = static_cast<string>(change.document["name"s]);
                    if(name == "old-post"s)
                        saw_old_post = true;
                    if(name == "old-put"s)
                        saw_old_put = true;
                    if(name == "new-post"s)
                        saw_new_post = true;
                    if(name == "new-put"s)
                        saw_new_put = true;
                }
                require_false(removed_post);
                require_false(removed_put);
                require_true(removed_dropped);
                require_false(saw_old_post);
                require_false(saw_old_put);
                require_true(saw_new_post);
                require_true(saw_new_put);
            }

            auto saw_delete = false;
            {
                using xson::fson::operator >>;
                auto storage = std::ifstream{test_file, std::ios::binary};
                while(storage.peek() != std::char_traits<char>::eof())
                {
                    auto metadata = yar::db::metadata{};
                    auto document = object{};
                    storage >> metadata >> document;
                    require_true(static_cast<bool>(storage));
                    if(metadata.status != yar::db::metadata::deleted)
                        continue;
                    saw_delete = true;
                    require_eq(metadata.collection, collection);
                    require_eq(static_cast<xson::integer_type>(document["_id"s]), dropped_id);
                }
            }
            require_true(saw_delete);

            auto reopened = yar::db::engine{test_file};
            auto post_docs = object{};
            require_true(reopened.read(collection, object{{"_id"s, post_id}}, post_docs));
            require_eq(static_cast<string>(post_docs[0]["name"s]), "new-post"s);
            auto put_docs = object{};
            require_true(reopened.read(collection, object{{"_id"s, put_id}}, put_docs));
            require_eq(static_cast<string>(put_docs[0]["name"s]), "new-put"s);
            auto gone = object{};
            require_false(reopened.read(collection, object{{"_id"s, dropped_id}}, gone));
            require_true(reopened.reindex().has_value());
            post_docs = object{};
            require_true(reopened.read(collection, object{{"_id"s, post_id}}, post_docs));
            require_eq(static_cast<string>(post_docs[0]["name"s]), "new-post"s);
            put_docs = object{};
            require_true(reopened.read(collection, object{{"_id"s, put_id}}, put_docs));
            require_eq(static_cast<string>(put_docs[0]["name"s]), "new-put"s);
        };

        section("A full deleted successor keeps the live document") = []
        {
            // A multi-update that cannot be truncated used to stamp each
            // complete successor deleted. That status is a tombstone, so
            // reopen erased the still-committed prior. A full document is not
            // an appended {_id} marker and must not hide the live row.
            const auto test_file = "./engine_neutralized_successor_test.db";
            const auto setup = fixture{test_file};
            constexpr auto collection = "kept"s;
            auto id = xson::integer_type{0};
            auto other = xson::integer_type{0};
            {
                auto engine = yar::db::engine{test_file};
                require_true(engine.index(collection, {"name"s}).has_value());
                auto first = object{{"name"s, "ada"s}};
                auto second = object{{"name"s, "bea"s}};
                require_true(engine.create(collection, first).has_value());
                require_true(engine.create(collection, second).has_value());
                id = static_cast<xson::integer_type>(first["_id"s]);
                other = static_cast<xson::integer_type>(second["_id"s]);
            }

            {
                using xson::fson::operator <<;
                auto storage = std::fstream{test_file, std::ios::in | std::ios::out | std::ios::binary};
                require_true(storage.is_open());
                storage.seekp(0, std::ios::end);
                auto metadata = yar::db::metadata{std::string{collection}};
                metadata.status = yar::db::metadata::deleted;
                auto successor = object{{"_id"s, id}, {"name"s, "ada-new"s}};
                storage << metadata << successor;
                storage.flush();
                require_false(storage.fail());
            }

            auto reopened = yar::db::engine{test_file};
            auto ada = object{};
            require_true(reopened.read(collection, object{{"_id"s, id}}, ada));
            require_eq(ada.size(), 1u);
            require_eq(static_cast<string>(ada[0]["name"s]), "ada"s);
            auto by_name = object{};
            require_true(reopened.read(collection, object{{"name"s, "ada"s}}, by_name));
            require_eq(by_name.size(), 1u);
            auto bea = object{};
            require_true(reopened.read(collection, object{{"_id"s, other}}, bea));
            require_eq(static_cast<string>(bea[0]["name"s]), "bea"s);
            auto renamed = object{};
            require_false(reopened.read(collection, object{{"name"s, "ada-new"s}}, renamed));
            require_eq(reopened.count(collection, object{}), 2u);

            const auto feed = reopened.delta(collection, 0);
            require_true(feed.has_value());
            require_eq(feed->changes.size(), 2u);
            require_false(feed->changes[0].removed);
            require_false(feed->changes[1].removed);

            require_true(reopened.reindex().has_value());
            ada = object{};
            require_true(reopened.read(collection, object{{"_id"s, id}}, ada));
            require_eq(static_cast<string>(ada[0]["name"s]), "ada"s);
            require_eq(reopened.count(collection, object{}), 2u);
        };
    };

#if defined(__linux__)
    test_case("appended delete records keep a live document when truncate fails, [yardb]") = []
    {
        using namespace tester::basic;
        using namespace tester::assertions;

        if(std::getenv("YARDB_FAILED_APPEND_CHILD") != nullptr)
        {
            failed_append_keeps_live_document(failed_append_successor_bytes());
            return;
        }
        require_eq(spawn_failed_truncate_child(
            "keep a live document when truncate fails"sv,
            "engine_failed_append_live.db"sv), 0);
    };

    test_case("failed delete leaves both documents live, [yardb]") = []
    {
        using namespace tester::basic;
        using namespace tester::assertions;

        if(std::getenv("YARDB_FAILED_APPEND_CHILD") != nullptr)
        {
            failed_delete_keeps_live_documents(failed_delete_marker_bytes());
            return;
        }
        require_eq(spawn_failed_truncate_child(
            "failed delete leaves both documents live"sv,
            "engine_failed_delete_live.db"sv), 0);
    };
#endif // defined(__linux__)

    test_case("group writes keep the history chain, [yardb]") = []
    {
        const auto test_file = "./engine_group_history_chain_test.db";
        const auto setup = fixture{test_file};
        constexpr auto collection = "grouped_history"s;
        auto id = xson::integer_type{0};
        {
            auto engine = yar::db::engine{test_file};
            auto original = object{{"name"s, "v1"s}};
            require_true(engine.create(collection, original).has_value());
            id = original["_id"s];

            auto requests = std::vector<yar::db::batch_request>{};
            auto patch = yar::db::batch_request{};
            patch.method = yar::db::batch_method::update;
            patch.collection = collection;
            patch.id = id;
            patch.body = object{{"name"s, "v2"s}};
            requests.push_back(std::move(patch));

            auto replaced = yar::db::batch_request{};
            replaced.method = yar::db::batch_method::replace;
            replaced.collection = collection;
            replaced.id = id;
            replaced.body = object{{"name"s, "v3"s}};
            requests.push_back(std::move(replaced));
            require_true(engine.apply_group(requests).has_value());

            auto history = object{};
            require_true(engine.history(collection, object{{"_id"s, id}}, history));
            require_eq(history.size(), 3u);
            require_eq(history[0]["name"s].get<string>(), "v3"s);
            require_eq(history[1]["name"s].get<string>(), "v2"s);
            require_eq(history[2]["name"s].get<string>(), "v1"s);
        }

        {
            auto engine = yar::db::engine{test_file};
            auto history = object{};
            require_true(engine.history(collection, object{{"_id"s, id}}, history));
            require_eq(history.size(), 3u);
            require_eq(history[0]["name"s].get<string>(), "v3"s);
            require_eq(history[2]["name"s].get<string>(), "v1"s);

            auto requests = std::vector<yar::db::batch_request>{};
            auto drop = yar::db::batch_request{};
            drop.method = yar::db::batch_method::destroy;
            drop.collection = collection;
            drop.id = id;
            requests.push_back(std::move(drop));

            auto recreated = yar::db::batch_request{};
            recreated.method = yar::db::batch_method::create;
            recreated.collection = collection;
            recreated.body = object{{"_id"s, id}, {"name"s, "v4"s}};
            requests.push_back(std::move(recreated));
            require_true(engine.apply_group(requests).has_value());

            history = object{};
            require_true(engine.history(collection, object{{"_id"s, id}}, history));
            require_eq(history.size(), 4u);
            require_eq(history[0]["name"s].get<string>(), "v4"s);
            require_eq(history[1]["name"s].get<string>(), "v3"s);
            require_eq(history[2]["name"s].get<string>(), "v2"s);
            require_eq(history[3]["name"s].get<string>(), "v1"s);
        }
    };

    test_case("group writes keep the history chain with a previous offset, [yardb]") = []
    {
        const auto test_file = "./engine_batch_previous_test.db";
        const auto setup = fixture{test_file};
        constexpr auto collection = "batch_previous"s;
        auto id = xson::integer_type{0};
        {
            auto engine = yar::db::engine{test_file};
            auto original = object{{"name"s, "v1"s}};
            require_true(engine.create(collection, original).has_value());
            id = original["_id"s];

            auto requests = std::vector<yar::db::batch_request>{};
            auto patch = yar::db::batch_request{};
            patch.method = yar::db::batch_method::update;
            patch.collection = collection;
            patch.id = id;
            patch.body = object{{"name"s, "v2"s}};
            requests.push_back(std::move(patch));

            auto replaced = yar::db::batch_request{};
            replaced.method = yar::db::batch_method::replace;
            replaced.collection = collection;
            replaced.id = id;
            replaced.body = object{{"name"s, "v3"s}};
            requests.push_back(std::move(replaced));
            require_true(engine.apply_group(requests).has_value());

            auto history = object{};
            require_true(engine.history(collection, object{{"_id"s, id}}, history));
            require_eq(history.size(), 3u);
            require_eq(history[0]["name"s].get<string>(), "v3"s);
            require_eq(history[1]["name"s].get<string>(), "v2"s);
            require_eq(history[2]["name"s].get<string>(), "v1"s);
        }

        using xson::fson::operator>>;
        auto storage = std::ifstream{test_file, std::ios::binary};
        auto v1_at = std::int64_t{-1};
        auto v2_at = std::int64_t{-1};
        auto v2_previous = std::int64_t{-1};
        auto v3_previous = std::int64_t{-1};
        while(storage.peek() != std::char_traits<char>::eof())
        {
            auto metadata = yar::db::metadata{};
            auto document = object{};
            storage >> metadata >> document;
            require_true(static_cast<bool>(storage));
            if(metadata.collection != collection or not document.has("name"s))
                continue;
            const auto name = document["name"s].get<string>();
            if(name == "v1"s)
            {
                v1_at = metadata.position;
                require_eq(metadata.previous, std::int64_t{-1});
            }
            else if(name == "v2"s)
            {
                v2_at = metadata.position;
                v2_previous = metadata.previous;
            }
            else if(name == "v3"s)
                v3_previous = metadata.previous;
        }
        require_gteq(v1_at, std::int64_t{0});
        require_eq(v2_previous, v1_at);
        require_eq(v3_previous, v2_at);
    };

    return true;
}

const auto test_registrar = test_set();

}
