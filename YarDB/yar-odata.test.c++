// Copyright (c) 2025-2026 Kaius Ruokonen. All rights reserved.
// SPDX-License-Identifier: MIT
// See the LICENSE file in the project root for full license text.

module yar;
import :odata;
import tester;
import std;
import net;
import xson;

namespace yar::odata_unit_test {

using namespace std;
using namespace std::string_literals;
using namespace std::string_view_literals;
using namespace xson;
using namespace yar::http::odata;
using namespace tester::basic;
using namespace tester::assertions;

inline auto parse_and_filter(std::string_view expr)
{
    const auto parsed = parse_filter(expr);
    if(parsed.has_or())
        throw std::runtime_error{"expected AND-only filter expression"};
    return std::make_pair(parsed.and_selector, parsed.and_string_filters);
}

inline auto filter_by_parsed(const object& docs, const parsed_filter& parsed)
{
    if(parsed.has_or())
        return filter_documents_by_or(docs, parsed.or_branches);

    const auto branches = std::vector<filter_branch>{
        filter_branch{
            parsed.and_selector,
            parsed.and_string_filters,
            parsed.and_negated_selectors,
            parsed.and_any_filters}};
    return filter_documents_by_or(docs, branches);
}

auto register_odata_tests()
{
    using namespace tester::bdd;

    // Test parse_metadata_level
    scenario("parse_metadata_level parses Accept header correctly, [yardb]") = []
    {
        given("Various Accept header values") = []
        {
            when("Accept header contains odata=fullmetadata") = []
            {
                auto headers = ::http::headers{};
                headers.set("accept"s, "application/json;odata=fullmetadata"s);
                
                then("Returns full metadata level") = [headers]
                {
                    const auto level = parse_metadata_level(headers);
                    require_eq(static_cast<int>(level), static_cast<int>(metadata_level::full));
                };
            };

            when("Accept header contains odata=minimalmetadata") = []
            {
                auto headers = ::http::headers{};
                headers.set("accept"s, "application/json;odata=minimalmetadata"s);
                
                then("Returns minimal metadata level") = [headers]
                {
                    const auto level = parse_metadata_level(headers);
                    require_eq(static_cast<int>(level), static_cast<int>(metadata_level::minimal));
                };
            };

            when("Accept header contains odata=nometadata") = []
            {
                auto headers = ::http::headers{};
                headers.set("accept"s, "application/json;odata=nometadata"s);
                
                then("Returns none metadata level") = [headers]
                {
                    const auto level = parse_metadata_level(headers);
                    require_eq(static_cast<int>(level), static_cast<int>(metadata_level::none));
                };
            };

            when("Accept header is missing") = []
            {
                auto headers = ::http::headers{};
                
                then("Returns none metadata level") = [headers]
                {
                    const auto level = parse_metadata_level(headers);
                    require_eq(static_cast<int>(level), static_cast<int>(metadata_level::none));
                };
            };

            when("Accept header has no odata parameter") = []
            {
                auto headers = ::http::headers{};
                headers.set("accept"s, "application/json"s);
                
                then("Returns none metadata level") = [headers]
                {
                    const auto level = parse_metadata_level(headers);
                    require_eq(static_cast<int>(level), static_cast<int>(metadata_level::none));
                };
            };
        };
    };

    // Test add_metadata
    scenario("add_metadata adds correct metadata based on level, [yardb]") = []
    {
        given("A document and collection name") = []
        {
            auto doc = xson::object{{"name"s, "Test"s}, {"value"s, 42}};
            const auto collection = "testitems"sv;
            
            when("Metadata level is none") = [doc, collection]
            {
                then("Document is unchanged") = [doc, collection]
                {
                    const auto result = add_metadata(doc, metadata_level::none, collection);
                    require_eq(result.size(), 2u);
                    require_false(result.has("@odata.context"s));
                };
            };

            when("Metadata level is minimal") = [doc, collection]
            {
                then("Document has @odata.context only") = [doc, collection]
                {
                    const auto result = add_metadata(doc, metadata_level::minimal, collection, 123);
                    require_true(result.has("@odata.context"s));
                    require_eq(result["@odata.context"s].get<string>(), "/$metadata#testitems/$entity"s);
                    require_false(result.has("@odata.id"s));
                };
            };

            when("Metadata level is full with ID") = [doc, collection]
            {
                then("Document has all metadata fields") = [doc, collection]
                {
                    const auto result = add_metadata(doc, metadata_level::full, collection, 123);
                    require_true(result.has("@odata.context"s));
                    require_eq(result["@odata.context"s].get<string>(), "/$metadata#testitems/$entity"s);
                    require_true(result.has("@odata.id"s));
                    require_eq(result["@odata.id"s].get<string>(), "/testitems/123"s);
                    require_true(result.has("@odata.editLink"s));
                    require_eq(result["@odata.editLink"s].get<string>(), "/testitems/123"s);
                };
            };

            when("Metadata level is full without ID") = [doc, collection]
            {
                then("Document has @odata.context but no ID fields") = [doc, collection]
                {
                    const auto result = add_metadata(doc, metadata_level::full, collection);
                    require_true(result.has("@odata.context"s));
                    require_eq(result["@odata.context"s].get<string>(), "/$metadata#testitems"s);
                    require_false(result.has("@odata.id"s));
                };
            };
        };
    };

    // Test add_metadata_to_array
    scenario("add_metadata_to_array wraps array with metadata, [yardb]") = []
    {
        given("An array of documents") = []
        {
            auto array = xson::object{xson::object::array{
                xson::object{{"name"s, "Item 1"s}, {"_id"s, 1}},
                xson::object{{"name"s, "Item 2"s}, {"_id"s, 2}}
            }};
            const auto collection = "testitems"sv;
            
            when("Metadata level is minimal") = [array, collection]
            {
                then("Array is wrapped with @odata.context and value") = [array, collection]
                {
                    const auto result = add_metadata_to_array(array, metadata_level::minimal, collection);
                    require_false(result.is_array());
                    require_true(result.has("@odata.context"s));
                    require_eq(result["@odata.context"s].get<string>(), "/$metadata#testitems"s);
                    require_true(result.has("value"s));
                    require_true(result["value"s].is_array());
                };
            };

            when("Metadata level is full") = [array, collection]
            {
                then("Array is wrapped and items have metadata") = [array, collection]
                {
                    const auto result = add_metadata_to_array(array, metadata_level::full, collection);
                    require_true(result.has("@odata.context"s));
                    require_true(result.has("value"s));
                    const auto& items = result["value"s].get<xson::object::array>();
                    require_eq(items.size(), 2u);
                    require_true(items[0].has("@odata.context"s));
                    require_true(items[0].has("@odata.id"s));
                };
            };
        };
    };

    // Test parse_filter
    scenario("parse_filter parses various filter expressions, [yardb]") = []
    {
        given("Various filter expressions") = []
        {
            when("Filter is 'field eq value'") = []
            {
                then("Returns correct selector") = []
                {
                    const auto [selector, filters] = parse_and_filter("name eq 'John'"sv);
                    require_true(selector.has("name"s));
                    require_eq(selector["name"s].get<string>(), "John"s);
                    require_true(filters.empty());
                };
            };

            when("Filter is 'field ne value'") = []
            {
                then("Returns selector with $ne operator") = []
                {
                    const auto [selector, filters] = parse_and_filter("status ne 'deleted'"sv);
                    require_true(selector.has("status"s));
                    require_true(selector["status"s].has("$ne"s));
                    require_eq(selector["status"s]["$ne"s].get<string>(), "deleted"s);
                    require_true(filters.empty());
                };
            };

            when("Filter is 'field ne number'") = []
            {
                then("Returns selector with numeric $ne operator") = []
                {
                    const auto [selector, filters] = parse_and_filter("age ne 25"sv);
                    require_true(selector.has("age"s));
                    const auto json_str = xson::json::stringify(selector);
                    require_true(json_str.find("\"$ne\"") != std::string::npos);
                    require_true(json_str.find("25") != std::string::npos);
                    require_true(filters.empty());
                };
            };

            when("Filter is 'field gt number'") = []
            {
                then("Returns selector with $gt operator") = []
                {
                    const auto [selector, filters] = parse_and_filter("age gt 25"sv);
                    require_true(selector.has("age"s));
                    // Verify the structure by checking JSON stringification
                    const auto json_str = xson::json::stringify(selector);
                    require_true(json_str.find("\"$gt\"") != std::string::npos);
                    require_true(json_str.find("25") != std::string::npos);
                    require_true(filters.empty());
                };
            };

            when("Filter is 'field ge number'") = []
            {
                then("Returns selector with $gte operator") = []
                {
                    const auto [selector, filters] = parse_and_filter("age ge 25"sv);
                    require_true(selector.has("age"s));
                    const auto json_str = xson::json::stringify(selector);
                    require_true(json_str.find("\"$gte\"") != std::string::npos);
                    require_true(json_str.find("25") != std::string::npos);
                    require_true(filters.empty());
                };
            };

            when("Filter is 'field lt number'") = []
            {
                then("Returns selector with $lt operator") = []
                {
                    const auto [selector, filters] = parse_and_filter("age lt 100"sv);
                    require_true(selector.has("age"s));
                    const auto json_str = xson::json::stringify(selector);
                    require_true(json_str.find("\"$lt\"") != std::string::npos);
                    require_true(json_str.find("100") != std::string::npos);
                    require_true(filters.empty());
                };
            };

            when("Filter is 'field le number'") = []
            {
                then("Returns selector with $lte operator") = []
                {
                    const auto [selector, filters] = parse_and_filter("age le 100"sv);
                    require_true(selector.has("age"s));
                    const auto json_str = xson::json::stringify(selector);
                    require_true(json_str.find("\"$lte\"") != std::string::npos);
                    require_true(json_str.find("100") != std::string::npos);
                    require_true(filters.empty());
                };
            };

            when("Filter is 'field ge quoted day'") = []
            {
                then("Returns a string $gte") = []
                {
                    const auto [selector, filters] = parse_and_filter("tradeDate ge '2026-10-26'"sv);
                    require_true(filters.empty());
                    require_eq(selector["tradeDate"s]["$gte"s].get<string>(), "2026-10-26"s);
                };
            };

            when("Filter is 'field le quoted day'") = []
            {
                then("Returns a string $lte") = []
                {
                    const auto [selector, filters] = parse_and_filter("tradeDate le '2026-10-26'"sv);
                    require_true(filters.empty());
                    require_eq(selector["tradeDate"s]["$lte"s].get<string>(), "2026-10-26"s);
                };
            };

            when("Filter is 'startswith(field, value)'") = []
            {
                then("Returns string filter") = []
                {
                    const auto [selector, filters] = parse_and_filter("startswith(name, 'John')"sv);
                    require_true(selector.empty());
                    require_eq(filters.size(), 1u);
                    require_eq(filters[0].function, "startswith"sv);
                    require_eq(filters[0].field, "name"sv);
                    require_eq(filters[0].value, "John"sv);
                };
            };

            when("Filter is 'contains(field, value)'") = []
            {
                then("Returns string filter") = []
                {
                    const auto [selector, filters] = parse_and_filter("contains(email, '@example')"sv);
                    require_true(selector.empty());
                    require_eq(filters.size(), 1u);
                    require_eq(filters[0].function, "contains"sv);
                    require_eq(filters[0].field, "email"sv);
                    require_eq(filters[0].value, "@example"sv);
                };
            };

            when("Filter is 'endswith(field, value)'") = []
            {
                then("Returns string filter") = []
                {
                    const auto [selector, filters] = parse_and_filter("endswith(path, '.pdf')"sv);
                    require_true(selector.empty());
                    require_eq(filters.size(), 1u);
                    require_eq(filters[0].function, "endswith"sv);
                    require_eq(filters[0].field, "path"sv);
                    require_eq(filters[0].value, ".pdf"sv);
                };
            };

            when("Filter uses 'and' operator") = []
            {
                then("Returns merged selector") = []
                {
                    const auto [selector, filters] = parse_and_filter("age gt 25 and status eq 'active'"sv);
                    require_true(selector.has("age"s));
                    require_true(selector.has("status"s));
                    const auto json_str = xson::json::stringify(selector);
                    require_true(json_str.find("\"$gt\"") != std::string::npos);
                    require_true(json_str.find("25") != std::string::npos);
                    require_true(json_str.find("\"status\"") != std::string::npos);
                    require_true(json_str.find("\"active\"") != std::string::npos);
                    require_true(filters.empty());
                };
            };

            when("Filter ANDs equality with a range on the same field") = []
            {
                then("Keeps both $eq and $gt instead of last-write-wins") = []
                {
                    const auto [selector, filters] = parse_and_filter("age eq 10 and age gt 5"sv);
                    require_true(filters.empty());
                    require_true(selector.has("age"s));
                    require_true(selector["age"s].has("$eq"s));
                    require_true(selector["age"s].has("$gt"s));
                    require_eq(static_cast<xson::integer_type>(selector["age"s]["$eq"s]), 10);
                    require_eq(static_cast<xson::integer_type>(selector["age"s]["$gt"s]), 5);

                    // Reverse order must also preserve both predicates.
                    const auto [selector2, filters2] = parse_and_filter("age gt 5 and age eq 10"sv);
                    require_true(filters2.empty());
                    require_true(selector2["age"s].has("$eq"s));
                    require_true(selector2["age"s].has("$gt"s));
                    require_eq(static_cast<xson::integer_type>(selector2["age"s]["$eq"s]), 10);
                    require_eq(static_cast<xson::integer_type>(selector2["age"s]["$gt"s]), 5);
                };
            };

            when("Filter ANDs contradictory equalities on the same field") = []
            {
                then("Builds an impossible predicate that matches nothing") = []
                {
                    const auto [selector, filters] = parse_and_filter(
                        "status eq 'a' and status eq 'b'"sv);
                    require_true(filters.empty());
                    require_true(selector.has("status"s));
                    require_true(selector["status"s].has("$eq"s));
                    require_true(selector["status"s].has("$ne"s));
                    require_eq(selector["status"s]["$eq"s].get<string>(), "a"s);
                    require_eq(selector["status"s]["$ne"s].get<string>(), "a"s);

                    require_false(object{{"status"s, "a"s}}.match(selector));
                    require_false(object{{"status"s, "b"s}}.match(selector));
                };
            };

            when("Filter ANDs the same range operator twice on one field") = []
            {
                then("Keeps the tighter bound instead of last-write-wins") = []
                {
                    // Weaker bound last must not loosen the earlier predicate.
                    const auto [selector, filters] = parse_and_filter("age gt 20 and age gt 10"sv);
                    require_true(filters.empty());
                    require_true(selector.has("age"s));
                    require_true(selector["age"s].has("$gt"s));
                    require_false(selector["age"s].has("$eq"s));
                    require_eq(static_cast<xson::integer_type>(selector["age"s]["$gt"s]), 20);

                    const auto [selector2, filters2] = parse_and_filter("age lt 5 and age lt 10"sv);
                    require_true(filters2.empty());
                    require_eq(static_cast<xson::integer_type>(selector2["age"s]["$lt"s]), 5);
                };
            };

            when("Filter uses 'or' operator") = []
            {
                then("Returns two OR branches") = []
                {
                    const auto parsed = parse_filter("age gt 25 or status eq 'active'"sv);
                    require_true(parsed.has_or());
                    require_eq(parsed.or_branches.size(), 2u);
                    require_true(parsed.or_branches[0].selector.has("age"s));
                    require_true(parsed.or_branches[1].selector.has("status"s));
                };
            };

            when("Filter uses OData precedence (and before or)") = []
            {
                then("Splits into (a and b) or c") = []
                {
                    const auto parsed = parse_filter("age gt 25 and status eq 'active' or age lt 10"sv);
                    require_true(parsed.has_or());
                    require_eq(parsed.or_branches.size(), 2u);
                    require_true(parsed.or_branches[0].selector.has("age"s));
                    require_true(parsed.or_branches[0].selector.has("status"s));
                    require_true(parsed.or_branches[1].selector.has("age"s));
                    require_false(parsed.or_branches[1].selector.has("status"s));
                };
            };

            when("Filter uses 'in' operator with strings") = []
            {
                then("Returns selector with $in map") = []
                {
                    const auto [selector, filters] = parse_and_filter("status in ('active','pending')"sv);
                    require_true(filters.empty());
                    require_true(selector.has("status"s));

                    const auto& status_selector = selector["status"s];
                    require_true(status_selector.has("$in"s));
                    const auto& in_map = status_selector["$in"s];
                    require_eq(in_map.size(), 2u);
                    require_eq(in_map["0"s].get<string>(), "active"s);
                    require_eq(in_map["1"s].get<string>(), "pending"s);
                };
            };

            when("Filter uses 'in' operator with spaced strings") = []
            {
                then("Returns selector with $in map") = []
                {
                    const auto [selector, filters] = parse_and_filter("status in ('active', 'pending')"sv);
                    require_true(filters.empty());
                    require_true(selector.has("status"s));
                    require_eq(selector["status"s]["$in"s].size(), 2u);
                };
            };

            when("Filter uses 'in' operator with numbers") = []
            {
                then("Returns selector with numeric $in map") = []
                {
                    const auto [selector, filters] = parse_and_filter("id in (1, 2, 3)"sv);
                    require_true(filters.empty());
                    require_true(selector.has("id"s));
                    require_eq(static_cast<xson::integer_type>(selector["id"s]["$in"s]["0"s]), 1ll);
                    require_eq(static_cast<xson::integer_type>(selector["id"s]["$in"s]["2"s]), 3ll);
                };
            };

            when("Filter combines 'and' with 'in' operator") = []
            {
                then("Returns merged selector") = []
                {
                    const auto [selector, filters] = parse_and_filter("age gt 25 and status in ('active','pending')"sv);
                    require_true(filters.empty());
                    require_true(selector.has("age"s));
                    require_true(selector.has("status"s));
                    require_true(selector["status"s].has("$in"s));
                    const auto json_str = xson::json::stringify(selector);
                    require_true(json_str.find("\"$gt\"") != std::string::npos);
                    require_true(json_str.find("\"$in\"") != std::string::npos);
                };
            };

            when("Filter ANDs two overlapping 'in' lists on one field") = []
            {
                then("Intersects membership instead of last-write-wins") = []
                {
                    const auto [selector, filters] =
                        parse_and_filter("status in ('a','b') and status in ('b','c')"sv);
                    require_true(filters.empty());
                    require_true(selector.has("status"s));
                    require_true(selector["status"s].has("$in"s));
                    const auto& in_map = selector["status"s]["$in"s];
                    require_eq(in_map.size(), 1u);
                    require_eq(in_map["0"s].get<string>(), "b"s);

                    require_true(object{{"status"s, "b"s}}.match(selector));
                    require_false(object{{"status"s, "a"s}}.match(selector));
                    require_false(object{{"status"s, "c"s}}.match(selector));

                    const auto [empty_sel, empty_filters] =
                        parse_and_filter("status in ('a') and status in ('b')"sv);
                    require_true(empty_filters.empty());
                    require_eq(empty_sel["status"s]["$in"s].size(), 0u);
                    require_false(object{{"status"s, "a"s}}.match(empty_sel));
                    require_false(object{{"status"s, "b"s}}.match(empty_sel));
                };
            };

            when("Filter ANDs two inequalities on one field") = []
            {
                then("Unions exclusions into $nin instead of last-write-wins") = []
                {
                    const auto [selector, filters] =
                        parse_and_filter("status ne 'a' and status ne 'b'"sv);
                    require_true(filters.empty());
                    require_true(selector.has("status"s));
                    require_true(selector["status"s].has("$nin"s));
                    require_false(selector["status"s].has("$ne"s));
                    const auto& nin_map = selector["status"s]["$nin"s];
                    require_eq(nin_map.size(), 2u);
                    require_eq(nin_map["0"s].get<string>(), "a"s);
                    require_eq(nin_map["1"s].get<string>(), "b"s);

                    require_true(object{{"status"s, "c"s}}.match(selector));
                    require_false(object{{"status"s, "a"s}}.match(selector));
                    require_false(object{{"status"s, "b"s}}.match(selector));

                    // A later $ne must not resurrect a contradictory eq pair by
                    // overwriting the sentinel $ne that encodes impossibility.
                    const auto [contra, contra_filters] =
                        parse_and_filter("status eq 'a' and status eq 'b' and status ne 'c'"sv);
                    require_true(contra_filters.empty());
                    require_true(contra["status"s].has("$eq"s));
                    require_true(contra["status"s].has("$nin"s));
                    require_false(contra["status"s].has("$ne"s));
                    require_false(object{{"status"s, "a"s}}.match(contra));
                    require_false(object{{"status"s, "b"s}}.match(contra));
                    require_false(object{{"status"s, "c"s}}.match(contra));
                };
            };

            when("Filter uses empty 'in' list") = []
            {
                then("Throws invalid_argument") = []
                {
                    require_throws([]
                    {
                        parse_filter("status in ()"sv);
                    });
                };
            };

            when("Filter is delimiter-only or") = []
            {
                then("Throws instead of matching all documents") = []
                {
                    require_throws([]
                    {
                        parse_filter(" or "sv);
                    });
                    require_throws([]
                    {
                        parse_filter(" or  or "sv);
                    });
                };
            };

            when("Filter is delimiter-only and") = []
            {
                then("Throws instead of matching all documents") = []
                {
                    require_throws([]
                    {
                        parse_filter(" and "sv);
                    });
                };
            };

            when("Filter uses mixed-type 'in' list") = []
            {
                then("Throws invalid_argument") = []
                {
                    require_throws([]
                    {
                        parse_filter("status in ('active', 1)"sv);
                    });
                };
            };

            when("Filter uses nested property path") = []
            {
                then("Returns nested selector") = []
                {
                    const auto [selector, filters] = parse_and_filter("Customer/Country eq 'USA'"sv);
                    require_true(filters.empty());
                    require_true(selector.has("Customer"s));
                    require_true(selector["Customer"s].has("Country"s));
                    require_eq(selector["Customer"s]["Country"s].get<string>(), "USA"s);
                };
            };

            when("Filter combines nested paths with and") = []
            {
                then("Deep-merges nested selector") = []
                {
                    const auto [selector, filters] = parse_and_filter(
                        "Customer/Country eq 'USA' and Customer/Name eq 'Acme'"sv);
                    require_true(filters.empty());
                    require_true(selector["Customer"s].has("Country"s));
                    require_true(selector["Customer"s].has("Name"s));
                    require_eq(selector["Customer"s]["Country"s].get<string>(), "USA"s);
                    require_eq(selector["Customer"s]["Name"s].get<string>(), "Acme"s);
                };
            };

            when("Filter uses nested path in startswith") = []
            {
                then("Returns string filter with path") = []
                {
                    const auto [selector, filters] = parse_and_filter("startswith(Customer/Name, 'Ac')"sv);
                    require_true(selector.empty());
                    require_eq(filters.size(), 1u);
                    require_eq(filters[0].field, "Customer/Name"sv);
                    require_eq(filters[0].value, "Ac"sv);
                };
            };

            when("Filter value contains and inside quotes") = []
            {
                then("Parses as a single eq comparison") = []
                {
                    const auto [selector, filters] = parse_and_filter("description eq 'rock and roll'"sv);
                    require_true(filters.empty());
                    require_true(selector.has("description"s));
                    require_eq(selector["description"s].get<string>(), "rock and roll"s);
                };
            };

            when("Filter combines quoted and with a second predicate") = []
            {
                then("Splits only on top-level and") = []
                {
                    const auto [selector, filters] = parse_and_filter(
                        "name eq 'Smith and Sons' and city eq 'Boston'"sv);
                    require_true(filters.empty());
                    require_true(selector.has("name"s));
                    require_true(selector.has("city"s));
                    require_eq(selector["name"s].get<string>(), "Smith and Sons"s);
                    require_eq(selector["city"s].get<string>(), "Boston"s);
                };
            };

            when("Filter uses or with quoted or inside contains") = []
            {
                then("Splits only on top-level or") = []
                {
                    const auto parsed = parse_filter(
                        "contains(message, 'error or warning') or level eq 'critical'"sv);
                    require_true(parsed.has_or());
                    require_eq(parsed.or_branches.size(), 2u);
                    require_eq(parsed.or_branches[0].string_filters.size(), 1u);
                    require_eq(parsed.or_branches[0].string_filters[0].value, "error or warning"sv);
                    require_true(parsed.or_branches[1].selector.has("level"s));
                    require_eq(parsed.or_branches[1].selector["level"s].get<string>(), "critical"s);
                };
            };

            when("Filter function argument contains a comma") = []
            {
                then("Parses contains value with comma") = []
                {
                    const auto [selector, filters] = parse_and_filter("contains(tag, 'a,b')"sv);
                    require_true(selector.empty());
                    require_eq(filters.size(), 1u);
                    require_eq(filters[0].function, "contains"sv);
                    require_eq(filters[0].field, "tag"sv);
                    require_eq(filters[0].value, "a,b"sv);
                };
            };

            when("Filter in list value contains and") = []
            {
                then("Parses both quoted list entries") = []
                {
                    const auto [selector, filters] = parse_and_filter(
                        "status in ('active and pending','done')"sv);
                    require_true(filters.empty());
                    require_true(selector.has("status"s));
                    const auto& in_map = selector["status"s]["$in"s];
                    require_eq(in_map.size(), 2u);
                    require_eq(in_map["0"s].get<string>(), "active and pending"s);
                    require_eq(in_map["1"s].get<string>(), "done"s);
                };
            };

            when("Filter comparison value contains eq token") = []
            {
                then("Finds operator outside quotes") = []
                {
                    const auto [selector, filters] = parse_and_filter("note eq 'a eq b'"sv);
                    require_true(filters.empty());
                    require_true(selector.has("note"s));
                    require_eq(selector["note"s].get<string>(), "a eq b"s);
                };
            };

            when("Filter value contains in marker inside quotes") = []
            {
                then("Parses eq instead of hijacking as in") = []
                {
                    const auto [selector, filters] = parse_and_filter("note eq 'x in (y)'"sv);
                    require_true(filters.empty());
                    require_true(selector.has("note"s));
                    require_eq(selector["note"s].get<string>(), "x in (y)"s);
                };

                then("Parses contains instead of hijacking as in") = []
                {
                    const auto [selector, filters] = parse_and_filter("contains(note, 'a in (b)')"sv);
                    require_true(selector.empty());
                    require_eq(filters.size(), 1u);
                    require_eq(filters[0].function, "contains"sv);
                    require_eq(filters[0].field, "note"s);
                    require_eq(filters[0].value, "a in (b)"s);
                };
            };

            when("Filter string literal uses OData doubled quotes") = []
            {
                then("Unescapes eq value") = []
                {
                    const auto [selector, filters] = parse_and_filter("name eq 'O''Brien'"sv);
                    require_true(filters.empty());
                    require_eq(selector["name"s].get<string>(), "O'Brien"s);
                };

                then("Unescapes in list value") = []
                {
                    const auto [selector, filters] = parse_and_filter("name in ('O''Brien','Smith')"sv);
                    require_true(filters.empty());
                    require_eq(selector["name"s]["$in"s]["0"s].get<string>(), "O'Brien"s);
                    require_eq(selector["name"s]["$in"s]["1"s].get<string>(), "Smith"s);
                };

                then("Unescapes contains value") = []
                {
                    const auto [selector, filters] = parse_and_filter("contains(name, 'O''Brien')"sv);
                    require_true(selector.empty());
                    require_eq(filters.size(), 1u);
                    require_eq(filters[0].value, "O'Brien"s);
                };
            };
        };
    };

    scenario("parse_filter nested paths match documents, [yardb]") = []
    {
        given("Documents with nested Customer object") = []
        {
            auto docs = object{object::array{
                object{{"name"s, "Alice"s}, {"Customer"s, object{{"Country"s, "USA"s}, {"Name"s, "Acme"s}}}},
                object{{"name"s, "Bob"s}, {"Customer"s, object{{"Country"s, "UK"s}, {"Name"s, "Beta"s}}}}
            }};

            when("Selector uses nested eq filter") = [docs]
            {
                then("Returns matching documents") = [docs]
                {
                    const auto [selector, filters] = parse_and_filter("Customer/Country eq 'USA'"sv);
                    require_true(filters.empty());

                    auto result = object::array{};
                    for(const auto& doc : docs.get<object::array>())
                    {
                        if(doc.match(selector))
                            result.push_back(doc);
                    }

                    require_eq(result.size(), 1u);
                    require_eq(result[0]["name"s].get<string>(), "Alice"s);
                };
            };

            when("String filter uses nested startswith") = [docs]
            {
                then("Returns matching documents") = [docs]
                {
                    const auto [selector, filters] = parse_and_filter("startswith(Customer/Name, 'Ac')"sv);
                    require_true(selector.empty());

                    const auto filtered = apply_string_filters(docs, filters);
                    require_eq(filtered.get<object::array>().size(), 1u);
                    require_eq(filtered[0]["name"s].get<string>(), "Alice"s);
                };
            };

            when("Scalar filter targets an object-valued field") = [docs]
            {
                then("Matches nothing and does not throw") = [docs]
                {
                    // Customer is a nested object; Customer eq/ne must not
                    // throw bad_variant_access or falsely match every document.
                    const auto eq = parse_filter("Customer eq 'Acme'"sv);
                    require_false(eq.has_or());

                    auto eq_matches = 0u;
                    for(const auto& doc : docs.get<object::array>())
                    {
                        if(doc.match(eq.and_selector))
                            ++eq_matches;
                    }
                    require_eq(eq_matches, 0u);

                    const auto ne = parse_filter("Customer ne 'Acme'"sv);
                    require_false(ne.has_or());

                    auto ne_matches = 0u;
                    for(const auto& doc : docs.get<object::array>())
                    {
                        if(doc.match(ne.and_selector))
                            ++ne_matches;
                    }
                    require_eq(ne_matches, 0u);
                };
            };
        };
    };

    scenario("parse_filter grouping parentheses match documents, [yardb]") = []
    {
        given("Documents with name and status fields") = []
        {
            auto docs = object{object::array{
                object{{"name"s, "Alice"s}, {"status"s, "active"s}, {"age"s, 30}},
                object{{"name"s, "Bob"s}, {"status"s, "inactive"s}, {"age"s, 20}}
            }};

            when("Filter wraps a leaf in parentheses") = [docs]
            {
                then("Matches the same documents as the ungrouped filter") = [docs]
                {
                    const auto [selector, filters] = parse_and_filter("(name eq 'Alice')"sv);
                    require_true(filters.empty());
                    require_true(selector.has("name"s));
                    require_eq(selector["name"s].get<string>(), "Alice"s);

                    auto result = object::array{};
                    for(const auto& doc : docs.get<object::array>())
                    {
                        if(doc.match(selector))
                            result.push_back(doc);
                    }

                    require_eq(result.size(), 1u);
                    require_eq(result[0]["name"s].get<string>(), "Alice"s);
                };
            };

            when("Filter wraps an AND group in parentheses") = [docs]
            {
                then("Applies both predicates") = [docs]
                {
                    const auto [selector, filters] = parse_and_filter("(name eq 'Alice' and age gt 25)"sv);
                    require_true(filters.empty());

                    auto result = object::array{};
                    for(const auto& doc : docs.get<object::array>())
                    {
                        if(doc.match(selector))
                            result.push_back(doc);
                    }

                    require_eq(result.size(), 1u);
                    require_eq(result[0]["name"s].get<string>(), "Alice"s);
                };
            };

            when("Filter parenthesizes each OR branch") = [docs]
            {
                then("Matches either branch") = [docs]
                {
                    const auto parsed = parse_filter("(name eq 'Alice') or (status eq 'inactive')"sv);
                    require_true(parsed.has_or());
                    require_eq(parsed.or_branches.size(), 2u);

                    auto result = object::array{};
                    for(const auto& doc : docs.get<object::array>())
                    {
                        auto matched = false;
                        for(const auto& branch : parsed.or_branches)
                        {
                            if(doc.match(branch.selector))
                            {
                                matched = true;
                                break;
                            }
                        }
                        if(matched)
                            result.push_back(doc);
                    }

                    require_eq(result.size(), 2u);
                };
            };

            when("Filter parenthesizes each AND operand") = [docs]
            {
                then("Applies both leaf predicates") = [docs]
                {
                    const auto [selector, filters] = parse_and_filter("(name eq 'Alice') and (status eq 'active')"sv);
                    require_true(filters.empty());

                    auto result = object::array{};
                    for(const auto& doc : docs.get<object::array>())
                    {
                        if(doc.match(selector))
                            result.push_back(doc);
                    }

                    require_eq(result.size(), 1u);
                    require_eq(result[0]["name"s].get<string>(), "Alice"s);
                };
            };

            when("Filter groups OR before AND with parentheses") = [docs]
            {
                then("Distributes to matching OR branches") = [docs]
                {
                    // (Alice or Bob) and age>25 → Alice(30) matches; Bob(20) does not
                    const auto parsed = parse_filter(
                        "(name eq 'Alice' or name eq 'Bob') and age gt 25"sv);
                    require_true(parsed.has_or());
                    require_eq(parsed.or_branches.size(), 2u);

                    auto result = object::array{};
                    for(const auto& doc : docs.get<object::array>())
                    {
                        auto matched = false;
                        for(const auto& branch : parsed.or_branches)
                        {
                            if(doc.match(branch.selector))
                            {
                                matched = true;
                                break;
                            }
                        }
                        if(matched)
                            result.push_back(doc);
                    }

                    require_eq(result.size(), 1u);
                    require_eq(result[0]["name"s].get<string>(), "Alice"s);
                };
            };

            when("Filter groups OR after AND with parentheses") = [docs]
            {
                then("Keeps the AND outside the OR group") = [docs]
                {
                    // age>25 and (Alice or inactive) → Alice(30) matches; Bob inactive but age 20 does not
                    const auto parsed = parse_filter(
                        "age gt 25 and (name eq 'Alice' or status eq 'inactive')"sv);
                    require_true(parsed.has_or());
                    require_eq(parsed.or_branches.size(), 2u);

                    auto result = object::array{};
                    for(const auto& doc : docs.get<object::array>())
                    {
                        auto matched = false;
                        for(const auto& branch : parsed.or_branches)
                        {
                            if(doc.match(branch.selector))
                            {
                                matched = true;
                                break;
                            }
                        }
                        if(matched)
                            result.push_back(doc);
                    }

                    require_eq(result.size(), 1u);
                    require_eq(result[0]["name"s].get<string>(), "Alice"s);
                };
            };

            when("Filter uses nested outer parentheses") = []
            {
                then("Strips them before parsing") = []
                {
                    const auto [selector, filters] = parse_and_filter("((name eq 'Alice'))"sv);
                    require_true(filters.empty());
                    require_true(selector.has("name"s));
                    require_eq(selector["name"s].get<string>(), "Alice"s);
                };
            };

            when("Filter is empty parentheses") = []
            {
                then("Throws invalid_argument") = []
                {
                    auto thrown = false;
                    try
                    {
                        parse_filter("()"sv);
                    }
                    catch(const std::invalid_argument&)
                    {
                        thrown = true;
                    }
                    require_true(thrown);
                };
            };
        };
    };

    scenario("parse_filter same-field AND keeps all predicates, [yardb]") = []
    {
        given("Documents with overlapping ages and statuses") = []
        {
            const auto test_file = "./odata_same_field_and_test.db"s;

            when("Equality is AND-combined with a range on age") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("users"s, {"age"s}).has_value());

                auto young = object{{"name"s, "young"s}, {"age"s, 3ll}};
                auto exact = object{{"name"s, "exact"s}, {"age"s, 10ll}};
                auto older = object{{"name"s, "older"s}, {"age"s, 20ll}};
                require_true(engine.create("users"s, young).has_value());
                require_true(engine.create("users"s, exact).has_value());
                require_true(engine.create("users"s, older).has_value());

                // Last-write-wins would keep only age gt 5 and return exact+older.
                const auto parsed = parse_filter("age eq 10 and age gt 5"sv);
                const auto docs = read_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Returns only the equality match") = [docs, test_file]
                {
                    require_true(docs.is_array());
                    const auto& items = docs.get<object::array>();
                    require_eq(items.size(), 1u);
                    require_eq(items[0]["name"s].get<string>(), "exact"s);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("Contradictory equalities are AND-combined on status") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("users"s, {"status"s}).has_value());

                auto a = object{{"name"s, "A"s}, {"status"s, "a"s}};
                auto b = object{{"name"s, "B"s}, {"status"s, "b"s}};
                require_true(engine.create("users"s, a).has_value());
                require_true(engine.create("users"s, b).has_value());

                // Last-write-wins would keep only status eq 'b' and return B.
                const auto parsed = parse_filter("status eq 'a' and status eq 'b'"sv);
                const auto docs = read_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Returns no documents") = [docs, test_file]
                {
                    require_true(docs.is_array());
                    require_eq(docs.get<object::array>().size(), 0u);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("Same range operator is AND-combined with a looser bound last") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("users"s, {"age"s}).has_value());

                auto mid = object{{"name"s, "mid"s}, {"age"s, 15ll}};
                auto high = object{{"name"s, "high"s}, {"age"s, 25ll}};
                require_true(engine.create("users"s, mid).has_value());
                require_true(engine.create("users"s, high).has_value());

                // Last-write-wins would keep age gt 10 and return mid+high.
                const auto parsed = parse_filter("age gt 20 and age gt 10"sv);
                const auto docs = read_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Returns only ages above the tighter bound") = [docs, test_file]
                {
                    require_true(docs.is_array());
                    const auto& items = docs.get<object::array>();
                    require_eq(items.size(), 1u);
                    require_eq(items[0]["name"s].get<string>(), "high"s);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("Overlapping 'in' lists are AND-combined on status") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("users"s, {"status"s}).has_value());

                auto a = object{{"name"s, "A"s}, {"status"s, "a"s}};
                auto b = object{{"name"s, "B"s}, {"status"s, "b"s}};
                auto c = object{{"name"s, "C"s}, {"status"s, "c"s}};
                require_true(engine.create("users"s, a).has_value());
                require_true(engine.create("users"s, b).has_value());
                require_true(engine.create("users"s, c).has_value());

                // Last-write-wins would keep only ('b','c') and return B+C.
                const auto parsed =
                    parse_filter("status in ('a','b') and status in ('b','c')"sv);
                const auto docs = read_with_parsed_filter(engine, "users"s, object{}, parsed);
                const auto count = count_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Returns only the intersection member") = [docs, count, test_file]
                {
                    require_eq(count, 1u);
                    require_true(docs.is_array());
                    const auto& items = docs.get<object::array>();
                    require_eq(items.size(), 1u);
                    require_eq(items[0]["name"s].get<string>(), "B"s);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("Multiple inequalities are AND-combined on status") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("users"s, {"status"s}).has_value());

                auto a = object{{"name"s, "A"s}, {"status"s, "a"s}};
                auto b = object{{"name"s, "B"s}, {"status"s, "b"s}};
                auto c = object{{"name"s, "C"s}, {"status"s, "c"s}};
                require_true(engine.create("users"s, a).has_value());
                require_true(engine.create("users"s, b).has_value());
                require_true(engine.create("users"s, c).has_value());

                // Last-write-wins would keep only ne 'b' and incorrectly return A+C.
                const auto parsed = parse_filter("status ne 'a' and status ne 'b'"sv);
                const auto docs = read_with_parsed_filter(engine, "users"s, object{}, parsed);
                const auto count = count_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Returns only rows outside every excluded value") = [docs, count, test_file]
                {
                    require_eq(count, 1u);
                    require_true(docs.is_array());
                    const auto& items = docs.get<object::array>();
                    require_eq(items.size(), 1u);
                    require_eq(items[0]["name"s].get<string>(), "C"s);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };
        };
    };

    scenario("parse_filter or operator matches documents, [yardb]") = []
    {
        given("Documents with age and status fields") = []
        {
            auto docs = object{object::array{
                object{{"name"s, "Alice"s}, {"age"s, 30ll}, {"status"s, "active"s}},
                object{{"name"s, "Bob"s}, {"age"s, 20ll}, {"status"s, "active"s}},
                object{{"name"s, "Charlie"s}, {"age"s, 22ll}, {"status"s, "inactive"s}}
            }};

            when("Filter is age gt 25 or status eq 'active'") = [docs]
            {
                then("Returns union of matching documents") = [docs]
                {
                    const auto parsed = parse_filter("age gt 25 or status eq 'active'"sv);
                    require_true(parsed.has_or());

                    const auto result = filter_documents_by_or(docs, parsed.or_branches);
                    require_true(result.is_array());
                    const auto& items = result.get<object::array>();
                    require_eq(items.size(), 2u);
                    require_eq(items[0]["name"s].get<string>(), "Alice"s);
                    require_eq(items[1]["name"s].get<string>(), "Bob"s);
                };
            };
        };
    };

    scenario("parse_filter not operator matches documents, [yardb]") = []
    {
        given("Documents with name, email, and status") = []
        {
            auto docs = object{object::array{
                object{{"_id"s, 1ll}, {"name"s, "Alice"s}, {"email"s, "alice@example.com"s}, {"status"s, "active"s}},
                object{{"_id"s, 2ll}, {"name"s, "Bob"s}, {"email"s, "bob@test.com"s}, {"status"s, "deleted"s}},
                object{{"_id"s, 3ll}, {"name"s, "Charlie"s}, {"email"s, "charlie@example.com"s}, {"status"s, "active"s}},
                object{{"_id"s, 4ll}, {"name"s, "Dana"s}, {"status"s, "active"s}}
            }};

            when("Filter is not status eq 'deleted'") = [docs]
            {
                then("Negates via !match and excludes deleted") = [docs]
                {
                    const auto parsed = parse_filter("not status eq 'deleted'"sv);
                    require_false(parsed.has_or());
                    require_true(parsed.and_selector.empty());
                    require_true(parsed.and_string_filters.empty());
                    require_eq(parsed.and_negated_selectors.size(), 1u);
                    require_true(parsed.and_negated_selectors[0].has("status"s));

                    const auto result = filter_by_parsed(docs, parsed);
                    const auto& items = result.get<object::array>();
                    require_eq(items.size(), 3u);
                };
            };

            when("Filter is not contains(email, '@example')") = [docs]
            {
                then("Keeps docs without the substring including missing email") = [docs]
                {
                    const auto [selector, filters] = parse_and_filter("not contains(email, '@example')"sv);
                    require_true(selector.empty());
                    require_eq(filters.size(), 1u);
                    require_true(filters[0].negated);

                    const auto result = filter_by_parsed(
                        docs, parse_filter("not contains(email, '@example')"sv));
                    const auto& items = result.get<object::array>();
                    require_eq(items.size(), 2u);
                    require_eq(items[0]["name"s].get<string>(), "Bob"s);
                    require_eq(items[1]["name"s].get<string>(), "Dana"s);
                };
            };

            when("Filter is not (status eq 'active' and contains(email, '@example'))") = [docs]
            {
                then("Applies De Morgan across comparison and string filter") = [docs]
                {
                    const auto parsed = parse_filter(
                        "not (status eq 'active' and contains(email, '@example'))"sv);
                    require_true(parsed.has_or());

                    const auto result = filter_by_parsed(docs, parsed);
                    const auto& items = result.get<object::array>();
                    // Alice/Charlie match the inner AND → excluded; Bob and Dana remain.
                    require_eq(items.size(), 2u);
                    require_eq(items[0]["name"s].get<string>(), "Bob"s);
                    require_eq(items[1]["name"s].get<string>(), "Dana"s);
                };
            };

            when("Filter is not status eq 'deleted' and contains(email, '@example')") = [docs]
            {
                then("not binds tighter than and") = [docs]
                {
                    const auto result = filter_by_parsed(
                        docs,
                        parse_filter("not status eq 'deleted' and contains(email, '@example')"sv));
                    const auto& items = result.get<object::array>();
                    require_eq(items.size(), 2u);
                    require_eq(items[0]["name"s].get<string>(), "Alice"s);
                    require_eq(items[1]["name"s].get<string>(), "Charlie"s);
                };
            };

            when("Filter is not not contains(name, 'li')") = [docs]
            {
                then("Double negation restores positive contains") = [docs]
                {
                    const auto [selector, filters] = parse_and_filter("not not contains(name, 'li')"sv);
                    require_eq(filters.size(), 1u);
                    require_false(filters[0].negated);

                    const auto result = filter_by_parsed(
                        docs, parse_filter("not not contains(name, 'li')"sv));
                    const auto& items = result.get<object::array>();
                    require_eq(items.size(), 2u); // Alice, Charlie
                };
            };

            when("Filter is not not status eq 'deleted'") = [docs]
            {
                then("Double negation restores positive comparison") = [docs]
                {
                    // Inner not yields and_negated_selectors; outer not must
                    // restore the positive selector (not throw / match-all).
                    const auto parsed = parse_filter("not not status eq 'deleted'"sv);
                    require_false(parsed.has_or());
                    require_true(parsed.and_negated_selectors.empty());
                    require_true(parsed.and_selector.has("status"s));

                    const auto result = filter_by_parsed(docs, parsed);
                    const auto& items = result.get<object::array>();
                    require_eq(items.size(), 1u);
                    require_eq(items[0]["name"s].get<string>(), "Bob"s);
                };
            };

            when("Filter is not (age gt 5 and not age gt 10)") = []
            {
                then("De Morgan restores the inner not as a positive OR branch") = []
                {
                    // not (A and not B) = not A or B → age <= 5 or age > 10.
                    // Dropping and_negated_selectors leaves only not A and
                    // silently excludes ages above 10.
                    auto age_docs = object{object::array{
                        object{{"_id"s, 1ll}, {"name"s, "low"s}, {"age"s, 3ll}},
                        object{{"_id"s, 2ll}, {"name"s, "mid"s}, {"age"s, 7ll}},
                        object{{"_id"s, 3ll}, {"name"s, "high"s}, {"age"s, 15ll}}
                    }};

                    const auto parsed = parse_filter("not (age gt 5 and not age gt 10)"sv);
                    require_true(parsed.has_or());
                    require_eq(parsed.or_branches.size(), 2u);

                    const auto result = filter_by_parsed(age_docs, parsed);
                    const auto& items = result.get<object::array>();
                    require_eq(items.size(), 2u);
                    require_eq(items[0]["name"s].get<string>(), "low"s);
                    require_eq(items[1]["name"s].get<string>(), "high"s);
                };
            };

            when("Filter is not of two pairwise ORs") = [docs]
            {
                then("De Morgan stays within the OR-branch budget") = [docs]
                {
                    // 2×2 DNF → not rebuilds at most 2^4 = 16 OR branches.
                    const auto parsed = parse_filter(
                        "not ((status eq 'active' or status eq 'deleted') and "
                        "(name eq 'Alice' or name eq 'Bob'))"sv);
                    require_true(parsed.has_or());
                    require_true(parsed.or_branches.size() <= max_filter_or_branches);

                    const auto result = filter_by_parsed(docs, parsed);
                    const auto& items = result.get<object::array>();
                    // Only Charlie/Dana fail the inner AND (status/name pairs).
                    require_eq(items.size(), 2u);
                };
            };

            when("Filter is not Customer eq against nested objects") = []
            {
                then("Includes object-valued and missing Customer fields") = []
                {
                    // $eq→$ne rewrite matches nothing for object/array Customer
                    // (same as bare ne); logical not must use !match instead.
                    auto nested_docs = object{object::array{
                        object{
                            {"_id"s, 1ll},
                            {"name"s, "Alice"s},
                            {"Customer"s, object{{"Country"s, "USA"s}, {"Name"s, "Acme"s}}}},
                        object{
                            {"_id"s, 2ll},
                            {"name"s, "Bob"s},
                            {"Customer"s, object{{"Country"s, "UK"s}, {"Name"s, "Beta"s}}}},
                        object{{"_id"s, 3ll}, {"name"s, "Charlie"s}}
                    }};

                    const auto parsed = parse_filter("not Customer eq 'Acme'"sv);
                    require_false(parsed.has_or());
                    require_eq(parsed.and_negated_selectors.size(), 1u);

                    const auto result = filter_by_parsed(nested_docs, parsed);
                    require_eq(result.get<object::array>().size(), 3u);

                    const auto negated_conflict = parse_filter(
                        "not (Customer eq 'Acme' and Customer/Country eq 'USA')"sv);
                    const auto conflict_result = filter_by_parsed(nested_docs, negated_conflict);
                    // Inner AND is impossible for every document → not is a tautology.
                    require_eq(conflict_result.get<object::array>().size(), 3u);
                };
            };

            when("Filter is not of three pairwise ORs") = []
            {
                then("Rejects De Morgan CNF blow-up instead of allocating 3^8 branches") = []
                {
                    // Without a budget this becomes 3^8 = 6561 OR branches (and
                    // 4 pairs → 4^16 ≈ 4e9). Fail closed during parse.
                    auto threw = false;
                    try
                    {
                        std::ignore = parse_filter(
                            "not ((a eq 1 or a eq 2) and (b eq 1 or b eq 2) and "
                            "(c eq 1 or c eq 2))"sv);
                    }
                    catch(const std::invalid_argument&)
                    {
                        threw = true;
                    }
                    require_true(threw);
                };
            };

            when("Filter is a long unary not chain") = [docs]
            {
                then("Rejects nested not beyond the depth budget") = [docs]
                {
                    // parse_filter recurses once per leading not; without a
                    // depth cap a GET ?$filter=not%20not%20… leaf can exhaust
                    // the request-thread stack (and burn quadratic scan CPU).
                    auto expr = ""s;
                    for(std::size_t i = 0; i < max_filter_not_depth + 1; ++i)
                        expr += "not ";
                    expr += "status eq 'deleted'";

                    auto threw = false;
                    try
                    {
                        std::ignore = parse_filter(expr);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        threw = true;
                        require_true(std::string_view{e.what()}.contains("nested not"sv));
                    }
                    require_true(threw);

                    // Depth at the budget still parses. Even nesting restores
                    // the positive comparison (same as not not status eq …).
                    static_assert(max_filter_not_depth % 2u == 0u);
                    auto at_budget = ""s;
                    for(std::size_t i = 0; i < max_filter_not_depth; ++i)
                        at_budget += "not ";
                    at_budget += "status eq 'deleted'";
                    const auto parsed = parse_filter(at_budget);
                    require_false(parsed.has_or());
                    require_true(parsed.and_negated_selectors.empty());
                    require_true(parsed.and_selector.has("status"s));

                    const auto result = filter_by_parsed(docs, parsed);
                    require_eq(result.get<object::array>().size(), 1u);
                    require_eq(result.get<object::array>()[0]["name"s].get<string>(), "Bob"s);
                };

                then("Rejects oversized filter expressions") = []
                {
                    auto expr = "status eq '"s;
                    expr.append(max_filter_expression_length, 'x');
                    expr += "'";
                    require_true(expr.size() > max_filter_expression_length);

                    auto threw = false;
                    try
                    {
                        std::ignore = parse_filter(expr);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        threw = true;
                        require_true(std::string_view{e.what()}.contains("too long"sv));
                    }
                    require_true(threw);
                };
            };
        };
    };

    scenario("parse_filter ne operator matches documents, [yardb]") = []
    {
        given("Documents with status field") = []
        {
            auto docs = object::array{
                object{{"name"s, "Alice"s}, {"status"s, "active"s}},
                object{{"name"s, "Bob"s}, {"status"s, "deleted"s}},
                object{{"name"s, "Charlie"s}, {"status"s, "active"s}}
            };

            when("Selector uses parsed ne filter") = [docs]
            {
                then("Excludes matching documents") = [docs]
                {
                    const auto [selector, filters] = parse_and_filter("status ne 'deleted'"sv);
                    require_true(filters.empty());

                    auto result = object::array{};
                    for(const auto& doc : docs)
                    {
                        if(doc.match(selector))
                            result.push_back(doc);
                    }

                    require_eq(result.size(), 2u);
                    require_eq(result[0]["name"s].get<string>(), "Alice"s);
                    require_eq(result[1]["name"s].get<string>(), "Charlie"s);
                };
            };
        };
    };

    scenario("parse_filter in operator matches documents, [yardb]") = []
    {
        given("Documents with status field") = []
        {
            auto docs = object::array{
                object{{"name"s, "Alice"s}, {"status"s, "active"s}},
                object{{"name"s, "Bob"s}, {"status"s, "pending"s}},
                object{{"name"s, "Charlie"s}, {"status"s, "inactive"s}}
            };

            when("Selector uses parsed in filter") = [docs]
            {
                then("Returns only matching documents") = [docs]
                {
                    const auto [selector, filters] = parse_and_filter("status in ('active','pending')"sv);
                    require_true(filters.empty());

                    auto result = object::array{};
                    for(const auto& doc : docs)
                    {
                        if(doc.match(selector))
                            result.push_back(doc);
                    }

                    require_eq(result.size(), 2u);
                    require_eq(result[0]["name"s].get<string>(), "Alice"s);
                    require_eq(result[1]["name"s].get<string>(), "Bob"s);
                };
            };
        };
    };

    // Test apply_string_filters
    scenario("apply_string_filters filters documents correctly, [yardb]") = []
    {
        given("An array of documents and string filters") = []
        {
            auto docs = xson::object{xson::object::array{
                xson::object{{"name"s, "Alice"s}, {"email"s, "alice@example.com"s}},
                xson::object{{"name"s, "Bob"s}, {"email"s, "bob@test.com"s}},
                xson::object{{"name"s, "Charlie"s}, {"email"s, "charlie@example.com"s}}
            }};
            
            when("Filter is startswith(name, 'A')") = [docs]
            {
                then("Returns only documents starting with 'A'") = [docs]
                {
                    auto filters = std::vector<string_filter>{
                        {"startswith"sv, "name"s, "A"s}
                    };
                    const auto result = apply_string_filters(docs, filters);
                    require_true(result.is_array());
                    const auto& items = result.get<xson::object::array>();
                    require_eq(items.size(), 1u);
                    require_eq(items[0]["name"s].get<string>(), "Alice"s);
                };
            };

            when("Filter is contains(email, '@example')") = [docs]
            {
                then("Returns only documents with '@example' in email") = [docs]
                {
                    auto filters = std::vector<string_filter>{
                        {"contains"sv, "email"s, "@example"s}
                    };
                    const auto result = apply_string_filters(docs, filters);
                    require_true(result.is_array());
                    const auto& items = result.get<xson::object::array>();
                    require_eq(items.size(), 2u);
                };
            };

            when("Filter is endswith(email, '.com')") = [docs]
            {
                then("Returns all documents ending with '.com'") = [docs]
                {
                    auto filters = std::vector<string_filter>{
                        {"endswith"sv, "email"s, ".com"s}
                    };
                    const auto result = apply_string_filters(docs, filters);
                    require_true(result.is_array());
                    const auto& items = result.get<xson::object::array>();
                    require_eq(items.size(), 3u);
                };
            };
        };
    };

    scenario("startswith lowers to indexed prefix range, [yardb]") = []
    {
        given("prefix_exclusive_upper_bound helper") = []
        {
            when("Prefix is a single letter") = []
            {
                then("Upper bound increments the last byte") = []
                {
                    const auto upper = prefix_exclusive_upper_bound("A"sv);
                    require_true(upper.has_value());
                    require_eq(*upper, "B"s);
                };
            };

            when("Prefix is a word") = []
            {
                then("Upper bound increments the final character") = []
                {
                    const auto upper = prefix_exclusive_upper_bound("John"sv);
                    require_true(upper.has_value());
                    require_eq(*upper, "Joho"s);
                };
            };
        };

        given("Collection with indexed name field") = []
        {
            const auto test_file = "./startswith_index_test.db"s;

            when("read_with_parsed_filter uses startswith on indexed field") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                                require_true(engine.index("users"s, {"name"s}).has_value());

                auto alice = object{{"name"s, "Alice"s}};
                auto bob = object{{"name"s, "Bob"s}};
                auto charlie = object{{"name"s, "Charlie"s}};
                require_true(engine.create("users"s, alice).has_value());
                require_true(engine.create("users"s, bob).has_value());
                require_true(engine.create("users"s, charlie).has_value());

                const auto parsed = parse_filter("startswith(name, 'A')"sv);
                auto documents = read_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Returns only names with prefix A") = [documents]
                {
                    require_true(documents.is_array());
                    const auto& items = documents.get<object::array>();
                    require_eq(items.size(), 1u);
                    require_eq(items[0]["name"s].get<string>(), "Alice"s);
                };
            };

            when("lower_startswith_filters skips nested paths") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                                require_true(engine.index("users"s, {"Customer"s}).has_value());

                auto selector = object{};
                auto filters = std::vector<string_filter>{
                    {"startswith"sv, "Customer/Name"s, "Ac"s}
                };
                lower_startswith_filters(engine.indexed_keys("users"s), selector, filters);

                then("Keeps post-filter and leaves selector empty") = [selector, filters]
                {
                    require_true(selector.empty());
                    require_eq(filters.size(), 1u);
                    require_eq(filters[0].function, "startswith"sv);
                };
            };

            when("lower_startswith_filters builds range selector") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                                require_true(engine.index("users"s, {"name"s}).has_value());

                auto selector = object{};
                auto filters = std::vector<string_filter>{
                    {"startswith"sv, "name"s, "Al"s}
                };
                lower_startswith_filters(engine.indexed_keys("users"s), selector, filters);

                then("Moves constraint into selector and clears string filter") = [selector, filters]
                {
                    require_true(filters.empty());
                    require_true(selector.has("name"s));
                    require_true(selector["name"s].has("$gte"s));
                    require_true(selector["name"s].has("$lt"s));
                    require_eq(selector["name"s]["$gte"s].get<string>(), "Al"s);
                    require_eq(selector["name"s]["$lt"s].get<string>(), "Am"s);
                };
            };
        };
    };

    scenario("count_with_parsed_filter counts documents correctly, [yardb]") = []
    {
        given("Collection with indexed age and name fields") = []
        {
            const auto test_file = "./count_parsed_filter_test.db"s;

            when("Filter uses OR branches") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                                require_true(engine.index("users"s, {"age"s, "status"s}).has_value());

                auto alice = object{{"name"s, "Alice"s}, {"age"s, 30ll}, {"status"s, "active"s}},
                    bob = object{{"name"s, "Bob"s}, {"age"s, 20ll}, {"status"s, "active"s}},
                    charlie = object{{"name"s, "Charlie"s}, {"age"s, 22ll}, {"status"s, "inactive"s}};
                require_true(engine.create("users"s, alice).has_value());
                require_true(engine.create("users"s, bob).has_value());
                require_true(engine.create("users"s, charlie).has_value());

                const auto parsed = parse_filter("age gt 25 or status eq 'active'"sv);
                require_true(parsed.has_or());
                const auto count = count_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Returns union count without reading all documents into caller") = [count]
                {
                    require_eq(count, 2u);
                };
            };

            when("Filter uses contains post-filter") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                                require_true(engine.index("users"s, {"email"s}).has_value());

                auto alice = object{{"name"s, "Alice"s}, {"email"s, "alice@example.com"s}},
                    bob = object{{"name"s, "Bob"s}, {"email"s, "bob@test.com"s}},
                    charlie = object{{"name"s, "Charlie"s}, {"email"s, "charlie@example.org"s}};
                require_true(engine.create("users"s, alice).has_value());
                require_true(engine.create("users"s, bob).has_value());
                require_true(engine.create("users"s, charlie).has_value());

                const auto parsed = parse_filter("contains(email, '@example')"sv);
                require_false(parsed.has_or());
                const auto count = count_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Counts only documents matching string filter") = [count]
                {
                    require_eq(count, 2u);
                };
            };

            when("Filter uses indexed startswith lowered to range") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                                require_true(engine.index("users"s, {"name"s}).has_value());

                auto alice = object{{"name"s, "Alice"s}},
                    bob = object{{"name"s, "Bob"s}},
                    charlie = object{{"name"s, "Charlie"s}};
                require_true(engine.create("users"s, alice).has_value());
                require_true(engine.create("users"s, bob).has_value());
                require_true(engine.create("users"s, charlie).has_value());

                const auto parsed = parse_filter("startswith(name, 'A')"sv);
                require_false(parsed.has_or());
                const auto count = count_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Uses engine.count on lowered selector") = [count]
                {
                    require_eq(count, 1u);
                };
            };

            when("Filter uses ne operator") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                                require_true(engine.index("users"s, {"status"s}).has_value());

                auto alice = object{{"name"s, "Alice"s}, {"status"s, "active"s}},
                    bob = object{{"name"s, "Bob"s}, {"status"s, "deleted"s}},
                    charlie = object{{"name"s, "Charlie"s}, {"status"s, "active"s}};
                require_true(engine.create("users"s, alice).has_value());
                require_true(engine.create("users"s, bob).has_value());
                require_true(engine.create("users"s, charlie).has_value());

                const auto parsed = parse_filter("status ne 'deleted'"sv);
                const auto count = count_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Falls back to scan count via engine.count") = [count]
                {
                    require_eq(count, 2u);
                };
            };

            when("Filter ANDs equality with an impossible range on an indexed field") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("users"s, {"age"s}).has_value());

                auto young = object{{"name"s, "young"s}, {"age"s, 3ll}};
                auto exact = object{{"name"s, "exact"s}, {"age"s, 10ll}};
                require_true(engine.create("users"s, young).has_value());
                require_true(engine.create("users"s, exact).has_value());

                // Index-only $eq would count age==3; match requires age gt 5 too.
                const auto parsed = parse_filter("age eq 3 and age gt 5"sv);
                const auto count = count_with_parsed_filter(engine, "users"s, object{}, parsed);
                const auto docs = read_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Count matches empty read instead of index-only $eq size") = [count, docs, test_file]
                {
                    require_eq(count, 0u);
                    require_true(docs.is_array());
                    require_eq(docs.get<object::array>().size(), 0u);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("Filter ANDs exclusive and inclusive lower bounds on an indexed field") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("users"s, {"age"s}).has_value());

                auto mid = object{{"name"s, "mid"s}, {"age"s, 7ll}};
                auto high = object{{"name"s, "high"s}, {"age"s, 12ll}};
                require_true(engine.create("users"s, mid).has_value());
                require_true(engine.create("users"s, high).has_value());

                // Index-only $gt:5 would include age 7; match also requires age ge 10.
                const auto parsed = parse_filter("age gt 5 and age ge 10"sv);
                const auto count = count_with_parsed_filter(engine, "users"s, object{}, parsed);
                const auto docs = read_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Count matches read and excludes ages between the bounds") = [count, docs, test_file]
                {
                    require_eq(count, 1u);
                    require_true(docs.is_array());
                    require_eq(docs.get<object::array>().size(), 1u);
                    require_eq(docs.get<object::array>()[0]["name"s].get<string>(), "high"s);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("Filter ANDs an inverted range on an indexed field") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("users"s, {"age"s}).has_value());

                auto young = object{{"name"s, "young"s}, {"age"s, 3ll}};
                auto mid = object{{"name"s, "mid"s}, {"age"s, 10ll}};
                auto old = object{{"name"s, "old"s}, {"age"s, 20ll}};
                require_true(engine.create("users"s, young).has_value());
                require_true(engine.create("users"s, mid).has_value());
                require_true(engine.create("users"s, old).has_value());

                // Index view must treat {$gt:10,$lt:5} as empty (not UB / wild count).
                const auto parsed = parse_filter("age gt 10 and age lt 5"sv);
                const auto count = count_with_parsed_filter(engine, "users"s, object{}, parsed);
                const auto docs = read_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Count and read are empty") = [count, docs, test_file]
                {
                    require_eq(count, 0u);
                    require_true(docs.is_array());
                    require_eq(docs.get<object::array>().size(), 0u);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("Filter ANDs an inverted primary-key range") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                auto a = object{{"name"s, "a"s}};
                auto b = object{{"name"s, "b"s}};
                auto c = object{{"name"s, "c"s}};
                require_true(engine.create("users"s, a).has_value());
                require_true(engine.create("users"s, b).has_value());
                require_true(engine.create("users"s, c).has_value());

                const auto parsed = parse_filter("_id gt 10 and _id lt 5"sv);
                const auto count = count_with_parsed_filter(engine, "users"s, object{}, parsed);
                const auto docs = read_with_parsed_filter(engine, "users"s, object{}, parsed);

                then("Count and read are empty") = [count, docs, test_file]
                {
                    require_eq(count, 0u);
                    require_true(docs.is_array());
                    require_eq(docs.get<object::array>().size(), 0u);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };
        };
    };

    // Test apply_select
    scenario("apply_select projects fields correctly, [yardb]") = []
    {
        given("An array of documents") = []
        {
            auto docs = xson::object{xson::object::array{
                xson::object{{"_id"s, 1}, {"name"s, "Alice"s}, {"email"s, "alice@example.com"s}, {"age"s, 30}},
                xson::object{{"_id"s, 2}, {"name"s, "Bob"s}, {"email"s, "bob@test.com"s}, {"age"s, 25}}
            }};
            
            when("Select is 'name,email'") = [docs]
            {
                then("Returns only name and email fields plus _id") = [docs]
                {
                    const auto result = apply_select(docs, "name,email"sv);
                    require_true(result.is_array());
                    const auto& items = result.get<xson::object::array>();
                    require_eq(items.size(), 2u);
                    require_true(items[0].has("_id"s));
                    require_true(items[0].has("name"s));
                    require_true(items[0].has("email"s));
                    require_false(items[0].has("age"s));
                };
            };

            when("An expanded navigation is retained beside $select") = []
            {
                then("The navigation stays and unselected stored fields do not") = []
                {
                    auto customer = xson::object{{"_id"s, 7}, {"name"s, "Ada"s}};
                    auto row = xson::object{{"_id"s, 1}, {"sku"s, "A"s}, {"qty"s, 2}};
                    row["customer"s] = std::move(customer);
                    auto missing = xson::object{};
                    missing = nullptr;
                    auto missed = xson::object{{"_id"s, 2}, {"sku"s, "B"s}, {"qty"s, 1}};
                    missed["customer"s] = std::move(missing);
                    auto docs = xson::object{xson::object::array{std::move(row), std::move(missed)}};
                    const auto retained = std::vector<std::string>{"customer"s};

                    const auto result = apply_select(docs, "sku"sv, retained);
                    const auto& items = result.get<xson::object::array>();
                    require_eq(items.size(), 2u);
                    require_true(items[0].has("sku"s));
                    require_false(items[0].has("qty"s));
                    require_true(items[0]["customer"s].is_object());
                    require_eq(static_cast<string>(items[0]["customer"s]["name"s]), "Ada"s);
                    require_true(items[1].has("customer"s));
                    require_true(items[1]["customer"s].is_null());
                    require_false(items[1].has("qty"s));
                };
            };

            when("Select is empty") = [docs]
            {
                then("Returns documents unchanged") = [docs]
                {
                    const auto result = apply_select(docs, ""sv);
                    require_true(result.is_array());
                    const auto& items = result.get<xson::object::array>();
                    require_eq(items.size(), 2u);
                    require_true(items[0].has("_id"s));
                    require_true(items[0].has("name"s));
                    require_true(items[0].has("email"s));
                    require_true(items[0].has("age"s));
                };
            };
        };
    };

    // Test metadata generation with engine
    scenario("OData metadata generation from collections, [yardb]") = []
    {
        given("Database with collections containing various field types") = []
        {
            const auto test_file = "./metadata_test.db"s;
            
            when("Metadata is generated from collections") = [test_file]
            {
                // Remove any existing test file
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());
                
                {
                    auto engine = yar::db::engine{test_file};
                    
                    // Create collection with various field types
                                        auto user_doc = xson::object{
                        {"_id"s, 1ll},
                        {"name"s, "John"s},
                        {"age"s, 30ll},
                        {"salary"s, 50000.5},
                        {"active"s, true}
                    };
                    require_true(engine.create("users"s, user_doc).has_value());
                    
                    // Create another collection
                                        auto order_doc = xson::object{
                        {"_id"s, 1ll},
                        {"userId"s, 1ll},
                        {"total"s, 99.99}
                    };
                    require_true(engine.create("orders"s, order_doc).has_value());
                    
                    // Generate metadata (no locking needed in single-threaded test)
                    auto metadata = yar::http::odata::generate_metadata(engine);
                    
                    then("Metadata contains correct structure") = [metadata]
                    {
                        // Check version and container
                        require_eq(metadata["$Version"s].template get<std::string>(), "4.01"s);
                        require_eq(metadata["$EntityContainer"s].template get<std::string>(), "DefaultContainer"s);
                        
                        // Check EntitySets
                        require_true(metadata.has("EntitySets"s));
                        const auto& entity_sets = metadata["EntitySets"s].get<xson::object::array>();
                        require_true(entity_sets.size() >= 2u); // users and orders (may have more)
                        
                        // Check EntityTypes
                        require_true(metadata.has("EntityTypes"s));
                        const auto& entity_types = metadata["EntityTypes"s].get<xson::object::array>();
                        require_true(entity_types.size() >= 2u); // users and orders
                        
                        // Find users EntityType
                        auto users_type = std::find_if(entity_types.begin(), entity_types.end(),
                            [](const auto& t) { return t["Name"s].template get<std::string>() == "users"s; });
                        require_true(users_type != entity_types.end());
                        
                        // Check users has Key
                        require_true((*users_type).has("Key"s));
                        
                        // Check users has Property array
                        require_true((*users_type).has("Property"s));
                        const auto& users_properties = (*users_type)["Property"s].get<xson::object::array>();
                        require_true(users_properties.size() >= 4u); // _id, name, age, salary, active (at least)
                        
                        // Verify _id is in properties and is non-nullable Int64
                        auto id_prop = std::find_if(users_properties.begin(), users_properties.end(),
                            [](const auto& p) { return p["Name"s].template get<std::string>() == "_id"s; });
                        require_true(id_prop != users_properties.end());
                        require_eq((*id_prop)["Type"s].template get<std::string>(), "Edm.Int64"s);
                        const bool nullable = (*id_prop)["Nullable"s];
                        require_eq(nullable, false);
                        
                        // Check name field type
                        auto name_prop = std::find_if(users_properties.begin(), users_properties.end(),
                            [](const auto& p) { return p["Name"s].template get<std::string>() == "name"s; });
                        require_true(name_prop != users_properties.end());
                        require_eq((*name_prop)["Type"s].template get<std::string>(), "Edm.String"s);
                        
                        // Check age field type
                        auto age_prop = std::find_if(users_properties.begin(), users_properties.end(),
                            [](const auto& p) { return p["Name"s].template get<std::string>() == "age"s; });
                        require_true(age_prop != users_properties.end());
                        require_eq((*age_prop)["Type"s].template get<std::string>(), "Edm.Int64"s);
                        
                        // Check salary field type
                        auto salary_prop = std::find_if(users_properties.begin(), users_properties.end(),
                            [](const auto& p) { return p["Name"s].template get<std::string>() == "salary"s; });
                        require_true(salary_prop != users_properties.end());
                        require_eq((*salary_prop)["Type"s].template get<std::string>(), "Edm.Double"s);
                        
                        // Check active field type
                        auto active_prop = std::find_if(users_properties.begin(), users_properties.end(),
                            [](const auto& p) { return p["Name"s].template get<std::string>() == "active"s; });
                        require_true(active_prop != users_properties.end());
                        require_eq((*active_prop)["Type"s].template get<std::string>(), "Edm.Boolean"s);
                    };
                }
                
                // Cleanup
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());
            };
        };
    };

    scenario("relationship naming helpers for $expand, [yardb]") = []
    {
        given("Plural collection names") = []
        {
            when("Singularizing common plurals") = []
            {
                then("ies and trailing s rules apply") = []
                {
                    check_eq(singularize_collection_name("customers"sv), "customer"s);
                    check_eq(singularize_collection_name("orders"sv), "order"s);
                    check_eq(singularize_collection_name("categories"sv), "category"s);
                    check_eq(singularize_collection_name("address"sv), "address"s);
                };
            };

            when("Pluralizing singular navigation names") = []
            {
                then("y→ies and append-s rules apply") = []
                {
                    check_eq(pluralize_collection_name("customer"sv), "customers"s);
                    check_eq(pluralize_collection_name("order"sv), "orders"s);
                    check_eq(pluralize_collection_name("category"sv), "categories"s);
                    check_eq(pluralize_collection_name("key"sv), "keys"s);
                };
            };

            when("Parsing $expand lists") = []
            {
                then("Comma-separated snake_case names are kept") = []
                {
                    const auto navs = parse_expand_navigations("customer, product"sv);
                    require_true(navs.has_value());
                    require_eq(navs->size(), 2u);
                    check_eq(navs->at(0).name, "customer"s);
                    require_false(navs->at(0).select.has_value());
                    check_eq(navs->at(1).name, "product"s);
                    require_false(navs->at(1).select.has_value());
                };

                then("Nested $select names the kept properties") = []
                {
                    const auto navs = parse_expand_navigations(
                        "customer($select=name),instrument($select=name,isin)"sv);
                    require_true(navs.has_value());
                    require_eq(navs->size(), 2u);
                    check_eq(navs->at(0).name, "customer"s);
                    require_true(navs->at(0).select.has_value());
                    require_eq(navs->at(0).select->size(), 1u);
                    check_eq(navs->at(0).select->at(0), "name"s);
                    check_eq(navs->at(1).name, "instrument"s);
                    require_true(navs->at(1).select.has_value());
                    require_eq(navs->at(1).select->size(), 2u);
                    check_eq(navs->at(1).select->at(0), "name"s);
                    check_eq(navs->at(1).select->at(1), "isin"s);
                };

                then("An unknown option or a bad $select is rejected") = []
                {
                    const auto join_key = parse_expand_navigations("instrument($isin=isin)"sv);
                    require_false(join_key.has_value());
                    check_true(join_key.error().contains("not supported"sv));

                    const auto unknown = parse_expand_navigations("customer($top=1)"sv);
                    require_false(unknown.has_value());

                    const auto empty_select = parse_expand_navigations("customer($select=)"sv);
                    require_false(empty_select.has_value());
                    check_true(empty_select.error().contains("$select"sv));

                    const auto nested = parse_expand_navigations("customer($select=name/city)"sv);
                    require_false(nested.has_value());
                    check_true(nested.error().contains("top-level"sv));

                    const auto trailing = parse_expand_navigations("customer($select=name,)"sv);
                    require_false(trailing.has_value());
                };
            };
        };
    };

    scenario("parse_orderby accepts several fields, [yardb]") = []
    {
        given("A comma-separated $orderby value") = []
        {
            when("Parsing settlement keys and a mixed direction") = []
            {
                then("Each field keeps its own direction") = []
                {
                    const auto settlement = parse_orderby(
                        "settlementDate,tradeDate,creationDateTime,UID"sv);
                    require_eq(settlement.size(), 4u);
                    check_eq(settlement[0].field, "settlementDate"s);
                    check_eq(settlement[3].field, "UID"s);
                    require_false(settlement[0].descending);
                    require_false(settlement[3].descending);

                    const auto mixed = parse_orderby("country, age desc"sv);
                    require_eq(mixed.size(), 2u);
                    check_eq(mixed[0].field, "country"s);
                    require_false(mixed[0].descending);
                    check_eq(mixed[1].field, "age"s);
                    require_true(mixed[1].descending);

                    const auto flipped = parse_orderby("age desc,country"sv);
                    require_eq(flipped.size(), 2u);
                    require_true(flipped[0].descending);
                    require_false(flipped[1].descending);
                };
            };

            when("The value is empty, has a trailing comma, or a ninth field") = []
            {
                then("Parsing is rejected") = []
                {
                    require_throws_as<std::invalid_argument>([] {
                        std::ignore = parse_orderby(""sv);
                    });
                    require_throws_as<std::invalid_argument>([] {
                        std::ignore = parse_orderby("age desc,"sv);
                    });
                    require_throws_as<std::invalid_argument>([] {
                        std::ignore = parse_orderby("a,b,c,d,e,f,g,h,i"sv);
                    });
                    require_throws_as<std::invalid_argument>([] {
                        std::ignore = parse_orderby("country/name"sv);
                    });
                    require_throws_as<std::invalid_argument>([] {
                        std::ignore = parse_orderby("age sideways"sv);
                    });
                };
            };

            when("Documents tie on the first key") = []
            {
                then("The next field, then _id, decides the order") = []
                {
                    auto documents = xson::object{xson::object::array{
                        xson::object{{"_id"s, 3ll}, {"country"s, "fi"s}, {"age"s, 40ll}},
                        xson::object{{"_id"s, 1ll}, {"country"s, "fi"s}, {"age"s, 20ll}},
                        xson::object{{"_id"s, 2ll}, {"country"s, "fi"s}, {"age"s, 20ll}},
                        xson::object{{"_id"s, 4ll}, {"country"s, "se"s}, {"age"s, 10ll}}
                    }};

                    const auto keys = parse_orderby("country,age desc"sv);
                    yar::db::apply_orderby(documents, keys);
                    const auto& rows = documents.get<xson::object::array>();
                    require_eq(rows.size(), 4u);
                    check_eq(static_cast<xson::integer_type>(rows[0]["_id"s]), 3);
                    check_eq(static_cast<xson::integer_type>(rows[1]["_id"s]), 1);
                    check_eq(static_cast<xson::integer_type>(rows[2]["_id"s]), 2);
                    check_eq(static_cast<xson::integer_type>(rows[3]["_id"s]), 4);
                };
            };

            when("Every named field is equal") = []
            {
                then("The tie breaks on _id ascending") = []
                {
                    auto documents = xson::object{xson::object::array{
                        xson::object{{"_id"s, 3ll}, {"UID"s, "A"s}},
                        xson::object{{"_id"s, 1ll}, {"UID"s, "A"s}},
                        xson::object{{"_id"s, 2ll}, {"UID"s, "A"s}}
                    }};
                    yar::db::apply_orderby(documents, parse_orderby("UID"sv));
                    const auto& rows = documents.get<xson::object::array>();
                    check_eq(static_cast<xson::integer_type>(rows[0]["_id"s]), 1);
                    check_eq(static_cast<xson::integer_type>(rows[1]["_id"s]), 2);
                    check_eq(static_cast<xson::integer_type>(rows[2]["_id"s]), 3);
                };
            };

            when("A value is missing or null") = []
            {
                then("It sorts after a present value in both directions") = []
                {
                    auto documents = xson::object{xson::object::array{
                        xson::object{{"_id"s, 1ll}, {"value"s, 1ll}},
                        xson::object{{"_id"s, 2ll}},
                        xson::object{{"_id"s, 3ll}},
                        xson::object{{"_id"s, 4ll}, {"value"s, 0ll}}
                    }};
                    documents[2]["value"s] = nullptr;

                    yar::db::apply_orderby(documents, parse_orderby("value"sv));
                    const auto& asc = documents.get<xson::object::array>();
                    check_eq(static_cast<xson::integer_type>(asc[0]["_id"s]), 4);
                    check_eq(static_cast<xson::integer_type>(asc[1]["_id"s]), 1);
                    check_eq(static_cast<xson::integer_type>(asc[2]["_id"s]), 2);
                    check_eq(static_cast<xson::integer_type>(asc[3]["_id"s]), 3);

                    yar::db::apply_orderby(documents, parse_orderby("value desc"sv));
                    const auto& desc = documents.get<xson::object::array>();
                    check_eq(static_cast<xson::integer_type>(desc[0]["_id"s]), 1);
                    check_eq(static_cast<xson::integer_type>(desc[1]["_id"s]), 4);
                    check_eq(static_cast<xson::integer_type>(desc[2]["_id"s]), 2);
                    check_eq(static_cast<xson::integer_type>(desc[3]["_id"s]), 3);
                };
            };

            when("Four settlement keys are all ascending") = []
            {
                then("Later keys break ties in listed order") = []
                {
                    auto documents = xson::object{xson::object::array{
                        xson::object{{"_id"s, 1ll}, {"settlementDate"s, "2024-01-02"s}, {"tradeDate"s, "2024-01-01"s}, {"creationDateTime"s, "T1"s}, {"UID"s, "B"s}},
                        xson::object{{"_id"s, 2ll}, {"settlementDate"s, "2024-01-01"s}, {"tradeDate"s, "2024-01-02"s}, {"creationDateTime"s, "T1"s}, {"UID"s, "A"s}},
                        xson::object{{"_id"s, 3ll}, {"settlementDate"s, "2024-01-01"s}, {"tradeDate"s, "2024-01-01"s}, {"creationDateTime"s, "T2"s}, {"UID"s, "A"s}},
                        xson::object{{"_id"s, 4ll}, {"settlementDate"s, "2024-01-01"s}, {"tradeDate"s, "2024-01-01"s}, {"creationDateTime"s, "T1"s}, {"UID"s, "B"s}},
                        xson::object{{"_id"s, 5ll}, {"settlementDate"s, "2024-01-01"s}, {"tradeDate"s, "2024-01-01"s}, {"creationDateTime"s, "T1"s}, {"UID"s, "A"s}}
                    }};
                    yar::db::apply_orderby(
                        documents,
                        parse_orderby("settlementDate,tradeDate,creationDateTime,UID"sv));
                    const auto& rows = documents.get<xson::object::array>();
                    check_eq(static_cast<xson::integer_type>(rows[0]["_id"s]), 5);
                    check_eq(static_cast<xson::integer_type>(rows[1]["_id"s]), 4);
                    check_eq(static_cast<xson::integer_type>(rows[2]["_id"s]), 3);
                    check_eq(static_cast<xson::integer_type>(rows[3]["_id"s]), 2);
                    check_eq(static_cast<xson::integer_type>(rows[4]["_id"s]), 1);
                };
            };
        };
    };

    scenario("parse_orderby and apply_orderby sort by field name, [yardb]") = []
    {
        given("Orderby expressions and an out-of-id document array") = []
        {
            when("Parsing field desc and asc") = []
            {
                then("Field name and descending flag are extracted") = []
                {
                    const auto desc = parse_orderby("value desc"sv);
                    require_eq(desc.size(), 1u);
                    check_eq(desc[0].field, "value"s);
                    require_true(desc[0].descending);

                    const auto asc = parse_orderby("value asc"sv);
                    require_eq(asc.size(), 1u);
                    check_eq(asc[0].field, "value"s);
                    require_false(asc[0].descending);

                    const auto bare = parse_orderby("age"sv);
                    require_eq(bare.size(), 1u);
                    check_eq(bare[0].field, "age"s);
                    require_false(bare[0].descending);
                };
            };

            when("Sorting documents whose _id order differs from value order") = []
            {
                then("Ascending and descending follow the field") = []
                {
                    auto documents = xson::object{xson::object::array{
                        xson::object{{"_id"s, 1ll}, {"value"s, 30ll}},
                        xson::object{{"_id"s, 2ll}, {"value"s, 10ll}},
                        xson::object{{"_id"s, 3ll}, {"value"s, 20ll}}
                    }};

                    yar::db::apply_orderby(documents, "value"sv, false);
                    const auto& asc = documents.get<xson::object::array>();
                    require_eq(asc.size(), 3u);
                    check_eq(static_cast<xson::integer_type>(asc[0]["value"s]), 10);
                    check_eq(static_cast<xson::integer_type>(asc[1]["value"s]), 20);
                    check_eq(static_cast<xson::integer_type>(asc[2]["value"s]), 30);

                    yar::db::apply_orderby(documents, "value"sv, true);
                    const auto& desc = documents.get<xson::object::array>();
                    check_eq(static_cast<xson::integer_type>(desc[0]["value"s]), 30);
                    check_eq(static_cast<xson::integer_type>(desc[1]["value"s]), 20);
                    check_eq(static_cast<xson::integer_type>(desc[2]["value"s]), 10);
                };
            };

            when("OR filter merge applies orderby before top") = []
            {
                const auto test_file = "./odata_orderby_or_test.db"s;

                then("Highest value wins with $orderby desc and $top") = [test_file]
                {
                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());

                    auto engine = yar::db::engine{test_file};
                    auto a = xson::object{{"status"s, "a"s}, {"value"s, 30ll}};
                    auto b = xson::object{{"status"s, "b"s}, {"value"s, 10ll}};
                    auto c = xson::object{{"status"s, "a"s}, {"value"s, 20ll}};
                    require_true(engine.create("items"s, a).has_value());
                    require_true(engine.create("items"s, b).has_value());
                    require_true(engine.create("items"s, c).has_value());

                    const auto parsed = parse_filter("status eq 'a' or status eq 'b'"sv);
                    auto selector = xson::object{
                        {"$orderby"s, "value"s},
                        {"$desc"s, true},
                        {"$top"s, 2ll}
                    };
                    const auto docs = read_with_parsed_filter(engine, "items"s, selector, parsed);
                    require_true(docs.is_array());
                    const auto& items = docs.get<xson::object::array>();
                    require_eq(items.size(), 2u);
                    check_eq(static_cast<xson::integer_type>(items[0]["value"s]), 30);
                    check_eq(static_cast<xson::integer_type>(items[1]["value"s]), 20);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("OR merge applies every orderby key before skip and top") = []
            {
                const auto test_file = "./odata_orderby_multi_or_test.db"s;

                then("The page is taken from the fully sorted merge") = [test_file]
                {
                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());

                    auto engine = yar::db::engine{test_file};
                    auto first = xson::object{{"status"s, "a"s}, {"country"s, "fi"s}, {"age"s, 20ll}};
                    auto second = xson::object{{"status"s, "b"s}, {"country"s, "fi"s}, {"age"s, 40ll}};
                    auto third = xson::object{{"status"s, "a"s}, {"country"s, "se"s}, {"age"s, 5ll}};
                    auto fourth = xson::object{{"status"s, "b"s}, {"country"s, "fi"s}, {"age"s, 20ll}};
                    require_true(engine.create("items"s, first).has_value());
                    require_true(engine.create("items"s, second).has_value());
                    require_true(engine.create("items"s, third).has_value());
                    require_true(engine.create("items"s, fourth).has_value());

                    auto selector = xson::object{{"$skip"s, 1ll}, {"$top"s, 1ll}};
                    set_orderby_selector(selector, parse_orderby("country,age desc"sv));
                    const auto docs = read_with_parsed_filter(
                        engine,
                        "items"s,
                        selector,
                        parse_filter("status eq 'a' or status eq 'b'"sv));
                    const auto& items = docs.get<xson::object::array>();
                    require_eq(items.size(), 1u);
                    check_eq(static_cast<xson::integer_type>(items[0]["_id"s]), 1);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("contains post-filter runs before $top") = []
            {
                const auto test_file = "./odata_contains_top_test.db"s;

                then("Matching rows outside the unfiltered window are not dropped") = [test_file]
                {
                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());

                    auto engine = yar::db::engine{test_file};
                    // First two docs do not match contains; later ones do.
                    // If $top is applied before the string filter, $top=2 yields [].
                    auto skip1 = xson::object{{"email"s, "a@test.com"s}};
                    auto skip2 = xson::object{{"email"s, "b@test.com"s}};
                    auto hit1 = xson::object{{"email"s, "c@example.com"s}};
                    auto hit2 = xson::object{{"email"s, "d@example.org"s}};
                    require_true(engine.create("users"s, skip1).has_value());
                    require_true(engine.create("users"s, skip2).has_value());
                    require_true(engine.create("users"s, hit1).has_value());
                    require_true(engine.create("users"s, hit2).has_value());

                    const auto parsed = parse_filter("contains(email, '@example')"sv);
                    auto selector = xson::object{{"$top"s, 2ll}};
                    const auto docs = read_with_parsed_filter(engine, "users"s, selector, parsed);
                    require_true(docs.is_array());
                    const auto& items = docs.get<xson::object::array>();
                    require_eq(items.size(), 2u);
                    check_eq(static_cast<std::string>(items[0]["email"s]), "c@example.com"s);
                    check_eq(static_cast<std::string>(items[1]["email"s]), "d@example.org"s);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };
        };
    };

    scenario("apply_expand nests related documents by singular_id, [yardb]") = []
    {
        given("An engine with customers and orders") = []
        {
            const auto test_file = "./odata_expand_test.db"s;

            when("Expanding customer on orders") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                auto customer = xson::object{{"name"s, "Ada"s}};
                require_true(engine.create("customers"s, customer).has_value());
                const auto customer_id = static_cast<xson::integer_type>(customer["_id"s]);

                auto order = xson::object{
                    {"customer_id"s, customer_id},
                    {"total"s, 19}
                };
                require_true(engine.create("orders"s, order).has_value());

                auto documents = xson::object{};
                require_true(engine.read("orders"s, xson::object{}, documents));
                const auto expanded = apply_expand(documents, "customer"sv, "orders"s, engine);

                then("Each order with customer_id nests the customer document") = [expanded, customer_id, test_file]
                {
                    require_true(expanded.is_array());
                    require_true(expanded.get<xson::object::array>().size() >= 1u);
                    const auto& doc = expanded.get<xson::object::array>()[0];
                    require_true(doc.has("customer"s));
                    require_true(doc["customer"s].is_object());
                    check_eq(static_cast<xson::integer_type>(doc["customer"s]["_id"s]), customer_id);
                    check_eq(static_cast<std::string>(doc["customer"s]["name"s]), "Ada"s);
                    check_eq(static_cast<xson::integer_type>(doc["customer_id"s]), customer_id);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("customer_id is a whole JSON number") = [test_file]
            {
                // JSON `1.0` is number_type. match() treats it as _id 1.
                // Treating every non-integer as unusable nested null and dropped the customer.
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                auto customer = xson::object{{"name"s, "Ada"s}};
                require_true(engine.create("customers"s, customer).has_value());
                const auto customer_id = static_cast<xson::integer_type>(customer["_id"s]);

                auto order = xson::object{
                    {"customer_id"s, static_cast<xson::number_type>(customer_id)},
                    {"total"s, 4}
                };
                require_true(order["customer_id"s].is_number());
                require_true(engine.create("orders"s, order).has_value());

                auto fractional = xson::object{
                    {"customer_id"s, static_cast<xson::number_type>(customer_id) + 0.5},
                    {"total"s, 5}
                };
                require_true(engine.create("orders"s, fractional).has_value());

                auto documents = xson::object{};
                require_true(engine.read("orders"s, xson::object{}, documents));
                const auto expanded = apply_expand(documents, "customer"sv, "orders"s, engine);

                then("A whole number nests the customer and a fraction nests null") = [expanded, customer_id, test_file]
                {
                    require_true(expanded.is_array());
                    auto saw_whole = false;
                    auto saw_fraction = false;
                    for(const auto& doc : expanded.get<xson::object::array>())
                    {
                        require_true(doc.has("customer_id"s));
                        require_true(doc["customer_id"s].is_number());
                        const auto key = static_cast<xson::number_type>(doc["customer_id"s]);
                        if(key == static_cast<xson::number_type>(customer_id))
                        {
                            require_true(doc.has("customer"s));
                            require_true(doc["customer"s].is_object());
                            check_eq(static_cast<xson::integer_type>(doc["customer"s]["_id"s]), customer_id);
                            check_eq(static_cast<std::string>(doc["customer"s]["name"s]), "Ada"s);
                            saw_whole = true;
                        }
                        else
                        {
                            require_true(doc.has("customer"s));
                            require_true(doc["customer"s].is_null());
                            saw_fraction = true;
                        }
                    }
                    require_true(saw_whole);
                    require_true(saw_fraction);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };
        };
    };

    scenario("apply_expand nests via unique secondary key, [yardb]") = []
    {
        given("Customers with a unique UID and orders with customer_UID") = []
        {
            const auto test_file = "./odata_expand_unique_test.db"s;

            when("Expanding customer by unique secondary") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("customers"s, {"UID"s}, {"UID"s}).has_value());

                auto customer = xson::object{{"name"s, "Ada"s}, {"UID"s, "C-9"s}};
                require_true(engine.create("customers"s, customer).has_value());
                const auto customer_id = static_cast<xson::integer_type>(customer["_id"s]);

                auto order = xson::object{
                    {"customer_UID"s, "C-9"s},
                    {"total"s, 19}
                };
                require_true(engine.create("orders"s, order).has_value());

                auto documents = xson::object{};
                require_true(engine.read("orders"s, xson::object{}, documents));
                const auto expanded = apply_expand(documents, "customer"sv, "orders"s, engine);

                then("Each order with customer_UID nests the matching customer") = [expanded, customer_id, test_file]
                {
                    require_true(expanded.is_array());
                    require_true(expanded.get<xson::object::array>().size() >= 1u);
                    const auto& doc = expanded.get<xson::object::array>()[0];
                    require_true(doc.has("customer"s));
                    require_true(doc["customer"s].is_object());
                    check_eq(static_cast<xson::integer_type>(doc["customer"s]["_id"s]), customer_id);
                    check_eq(static_cast<std::string>(doc["customer"s]["UID"s]), "C-9"s);
                    check_eq(static_cast<std::string>(doc["customer_UID"s]), "C-9"s);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("A missing unique secondary target nests null") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("customers"s, {"UID"s}, {"UID"s}).has_value());

                auto order = xson::object{
                    {"customer_UID"s, "missing"s},
                    {"total"s, 1}
                };
                require_true(engine.create("orders"s, order).has_value());

                auto documents = xson::object{};
                require_true(engine.read("orders"s, xson::object{}, documents));
                const auto expanded = apply_expand(documents, "customer"sv, "orders"s, engine);

                then("customer is null") = [expanded, test_file]
                {
                    require_true(expanded.is_array());
                    require_true(expanded.get<xson::object::array>().size() >= 1u);
                    const auto& doc = expanded.get<xson::object::array>()[0];
                    require_true(doc.has("customer"s));
                    require_true(doc["customer"s].is_null());

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("customer_id is preferred over customer_UID") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("customers"s, {"UID"s}, {"UID"s}).has_value());

                auto by_id = xson::object{{"name"s, "ById"s}, {"UID"s, "U-id"s}};
                require_true(engine.create("customers"s, by_id).has_value());
                const auto by_id_pk = static_cast<xson::integer_type>(by_id["_id"s]);

                auto by_uid = xson::object{{"name"s, "ByUid"s}, {"UID"s, "U-uid"s}};
                require_true(engine.create("customers"s, by_uid).has_value());

                auto order = xson::object{
                    {"customer_id"s, by_id_pk},
                    {"customer_UID"s, "U-uid"s},
                    {"total"s, 7}
                };
                require_true(engine.create("orders"s, order).has_value());

                auto documents = xson::object{};
                require_true(engine.read("orders"s, xson::object{}, documents));
                const auto expanded = apply_expand(documents, "customer"sv, "orders"s, engine);

                then("The primary key wins") = [expanded, by_id_pk, test_file]
                {
                    require_true(expanded.is_array());
                    const auto& doc = expanded.get<xson::object::array>()[0];
                    require_true(doc.has("customer"s));
                    require_true(doc["customer"s].is_object());
                    check_eq(static_cast<xson::integer_type>(doc["customer"s]["_id"s]), by_id_pk);
                    check_eq(static_cast<std::string>(doc["customer"s]["name"s]), "ById"s);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("A non-unique secondary field is ignored") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("customers"s, {"code"s}).has_value());

                auto customer = xson::object{{"name"s, "Ada"s}, {"code"s, "X1"s}};
                require_true(engine.create("customers"s, customer).has_value());

                auto order = xson::object{
                    {"customer_code"s, "X1"s},
                    {"total"s, 3}
                };
                require_true(engine.create("orders"s, order).has_value());

                auto documents = xson::object{};
                require_true(engine.read("orders"s, xson::object{}, documents));
                const auto expanded = apply_expand(documents, "customer"sv, "orders"s, engine);

                then("No customer navigation is nested") = [expanded, test_file]
                {
                    require_true(expanded.is_array());
                    const auto& doc = expanded.get<xson::object::array>()[0];
                    require_true(doc.has("customer_code"s));
                    require_false(doc.has("customer"s));

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };
        };
    };

    scenario("apply_expand $select keeps named properties and _id, [yardb]") = []
    {
        given("Orders that reference a customer and an instrument") = []
        {
            const auto test_file = "./odata_expand_select_test.db"s;

            when("Expanding with $select on each navigation") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                auto customer = xson::object{
                    {"name"s, "Ada"s},
                    {"city"s, "Turku"s},
                    {"isin"s, "FI0009000681"s}
                };
                require_true(engine.create("customers"s, customer).has_value());
                const auto customer_id = static_cast<xson::integer_type>(customer["_id"s]);

                auto instrument = xson::object{
                    {"isin"s, "FI0009000681"s},
                    {"name"s, "Nokia"s},
                    {"venue"s, "XHEL"s}
                };
                require_true(engine.create("instruments"s, instrument).has_value());
                const auto instrument_id = static_cast<xson::integer_type>(instrument["_id"s]);

                auto order = xson::object{
                    {"customer_id"s, customer_id},
                    {"instrument_id"s, instrument_id},
                    {"qty"s, 10}
                };
                require_true(engine.create("orders"s, order).has_value());

                auto documents = xson::object{};
                require_true(engine.read("orders"s, xson::object{}, documents));
                const auto expanded = apply_expand(
                    documents,
                    "customer($select=name),instrument($select=isin)"sv,
                    "orders"s,
                    engine);
                const auto both = apply_expand(
                    documents,
                    "customer($select=name,isin)"sv,
                    "orders"s,
                    engine);

                then("Each nested document keeps _id and the named properties") = [
                    expanded, both, customer_id, instrument_id, test_file]
                {
                    require_true(expanded.is_array());
                    const auto& doc = expanded.get<xson::object::array>()[0];
                    require_true(doc["customer"s].is_object());
                    check_eq(static_cast<xson::integer_type>(doc["customer"s]["_id"s]), customer_id);
                    check_eq(static_cast<std::string>(doc["customer"s]["name"s]), "Ada"s);
                    require_false(doc["customer"s].has("city"s));
                    require_false(doc["customer"s].has("isin"s));

                    require_true(doc["instrument"s].is_object());
                    check_eq(static_cast<xson::integer_type>(doc["instrument"s]["_id"s]), instrument_id);
                    check_eq(static_cast<std::string>(doc["instrument"s]["isin"s]), "FI0009000681"s);
                    require_false(doc["instrument"s].has("name"s));
                    require_false(doc["instrument"s].has("venue"s));
                    check_eq(static_cast<xson::integer_type>(doc["qty"s]), 10);

                    const auto& selected = both.get<xson::object::array>()[0]["customer"s];
                    check_eq(static_cast<std::string>(selected["name"s]), "Ada"s);
                    check_eq(static_cast<std::string>(selected["isin"s]), "FI0009000681"s);
                    require_true(selected.has("_id"s));
                    require_false(selected.has("city"s));

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("The related document is missing") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                auto order = xson::object{{"customer_id"s, 999999ll}, {"qty"s, 1}};
                require_true(engine.create("orders"s, order).has_value());

                auto documents = xson::object{};
                require_true(engine.read("orders"s, xson::object{}, documents));
                const auto expanded = apply_expand(
                    documents, "customer($select=name)"sv, "orders"s, engine);

                then("The navigation is null") = [expanded, test_file]
                {
                    const auto& doc = expanded.get<xson::object::array>()[0];
                    require_true(doc["customer"s].is_null());

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("$select is used with a unique secondary key") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("instruments"s, {"isin"s}, {"isin"s}).has_value());

                auto instrument = xson::object{
                    {"isin"s, "FI0009000681"s},
                    {"name"s, "Nokia"s}
                };
                require_true(engine.create("instruments"s, instrument).has_value());
                const auto instrument_id = static_cast<xson::integer_type>(instrument["_id"s]);

                auto order = xson::object{{"instrument_isin"s, "FI0009000681"s}, {"qty"s, 2}};
                require_true(engine.create("orders"s, order).has_value());

                auto documents = xson::object{};
                require_true(engine.read("orders"s, xson::object{}, documents));
                const auto expanded = apply_expand(
                    documents, "instrument($select=isin)"sv, "orders"s, engine);

                then("The nested instrument keeps _id and isin") = [expanded, instrument_id, test_file]
                {
                    const auto& nested = expanded.get<xson::object::array>()[0]["instrument"s];
                    require_true(nested.is_object());
                    check_eq(static_cast<xson::integer_type>(nested["_id"s]), instrument_id);
                    check_eq(static_cast<std::string>(nested["isin"s]), "FI0009000681"s);
                    require_false(nested.has("name"s));

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("The expand option is not $select") = [test_file]
            {
                then("apply_expand rejects it") = [test_file]
                {
                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());

                    auto engine = yar::db::engine{test_file};
                    auto documents = xson::object{xson::object::array{}};
                    require_throws_as<std::invalid_argument>([&] {
                        std::ignore = apply_expand(
                            documents, "instrument($isin=isin)"sv, "orders"s, engine);
                    });
                    require_throws_as<std::invalid_argument>([&] {
                        std::ignore = apply_expand(
                            documents, "customer($select=)"sv, "orders"s, engine);
                    });

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };
        };
    };

    scenario("parse_filter bool null and numeric cross-type, [yardb]") = []
    {
        given("Documents with boolean, null, and JSON double fields") = []
        {
            const auto test_file = "./odata_bool_null_numeric_test.db"s;

            when("Boolean and null literals are filtered") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("flags"s, {"active"s}).has_value());

                auto on = object{{"name"s, "on"s}};
                on["active"s] = true;
                auto off = object{{"name"s, "off"s}};
                off["active"s] = false;
                auto missing = object{{"name"s, "missing"s}};
                auto cleared = object{{"name"s, "cleared"s}};
                cleared["active"s] = nullptr;
                require_true(engine.create("flags"s, on).has_value());
                require_true(engine.create("flags"s, off).has_value());
                require_true(engine.create("flags"s, missing).has_value());
                require_true(engine.create("flags"s, cleared).has_value());

                const auto eq_true = parse_filter("active eq true"sv);
                const auto ne_true = parse_filter("active ne true"sv);
                const auto eq_null = parse_filter("active eq null"sv);
                const auto true_docs = read_with_parsed_filter(engine, "flags"s, object{}, eq_true);
                const auto ne_docs = read_with_parsed_filter(engine, "flags"s, object{}, ne_true);
                const auto null_docs = read_with_parsed_filter(engine, "flags"s, object{}, eq_null);

                then("Boolean and null literals match JSON bool/null values") = [=]()
                {
                    require_true(true_docs.is_array());
                    require_eq(true_docs.get<object::array>().size(), 1u);
                    require_eq(true_docs[0]["name"s].get<string>(), "on"s);

                    // Stringified "true" would make ne match the true document.
                    require_true(ne_docs.is_array());
                    auto ne_names = std::vector<std::string>{};
                    for(const auto& doc : ne_docs.get<object::array>())
                        ne_names.push_back(doc["name"s].get<string>());
                    require_false(std::ranges::contains(ne_names, "on"s));
                    require_true(std::ranges::contains(ne_names, "off"s));

                    require_true(null_docs.is_array());
                    require_eq(null_docs.get<object::array>().size(), 1u);
                    require_eq(null_docs[0]["name"s].get<string>(), "cleared"s);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("Integer filter compares against JSON doubles with an index") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                require_true(engine.index("scores"s, {"score"s}).has_value());

                auto high = object{{"name"s, "high"s}};
                high["score"s] = 100.0;
                auto low = object{{"name"s, "low"s}};
                low["score"s] = 3.5;
                auto exact_int = object{{"name"s, "exact"s}, {"score"s, 100ll}};
                require_true(engine.create("scores"s, high).has_value());
                require_true(engine.create("scores"s, low).has_value());
                require_true(engine.create("scores"s, exact_int).has_value());

                const auto lt = parse_filter("score lt 9"sv);
                const auto gt = parse_filter("score gt 0"sv);
                const auto eq = parse_filter("score eq 100"sv);
                const auto lt_docs = read_with_parsed_filter(engine, "scores"s, object{}, lt);
                const auto gt_docs = read_with_parsed_filter(engine, "scores"s, object{}, gt);
                const auto eq_docs = read_with_parsed_filter(engine, "scores"s, object{}, eq);
                const auto ordered = read_with_parsed_filter(
                    engine,
                    "scores"s,
                    object{{"$orderby"s, "score"s}, {"$top"s, 2ll}},
                    parse_filter("score gt 0"sv));

                then("Doubles are not ordered or matched by variant index") = [=]()
                {
                    require_true(lt_docs.is_array());
                    require_eq(lt_docs.get<object::array>().size(), 1u);
                    require_eq(lt_docs[0]["name"s].get<string>(), "low"s);

                    require_true(gt_docs.is_array());
                    require_eq(gt_docs.get<object::array>().size(), 3u);

                    require_true(eq_docs.is_array());
                    require_eq(eq_docs.get<object::array>().size(), 2u);

                    require_true(ordered.is_array());
                    require_eq(ordered.get<object::array>().size(), 2u);
                    require_eq(ordered[0]["name"s].get<string>(), "low"s);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("Parent and nested path AND is contradictory") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                auto acme = object{
                    {"name"s, "Alice"s},
                    {"Customer"s, object{{"Country"s, "USA"s}, {"Name"s, "Acme"s}}}};
                auto other = object{
                    {"name"s, "Bob"s},
                    {"Customer"s, object{{"Country"s, "UK"s}, {"Name"s, "Beta"s}}}};
                require_true(engine.create("clients"s, acme).has_value());
                require_true(engine.create("clients"s, other).has_value());

                // Last-write-wins kept only Country eq USA and returned Alice.
                const auto parsed = parse_filter(
                    "Customer eq 'Acme' and Customer/Country eq 'USA'"sv);
                const auto docs = read_with_parsed_filter(engine, "clients"s, object{}, parsed);
                const auto reversed = parse_filter(
                    "Customer/Country eq 'USA' and Customer eq 'Acme'"sv);
                const auto reversed_docs =
                    read_with_parsed_filter(engine, "clients"s, object{}, reversed);

                then("Both orders match nothing") = [=]()
                {
                    require_true(docs.is_array());
                    require_eq(docs.get<object::array>().size(), 0u);
                    require_true(reversed_docs.is_array());
                    require_eq(reversed_docs.get<object::array>().size(), 0u);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };

            when("not negates parent/nested conflict and object-valued eq") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                auto acme = object{
                    {"name"s, "Alice"s},
                    {"Customer"s, object{{"Country"s, "USA"s}, {"Name"s, "Acme"s}}}};
                auto other = object{
                    {"name"s, "Bob"s},
                    {"Customer"s, object{{"Country"s, "UK"s}, {"Name"s, "Beta"s}}}};
                auto missing = object{{"name"s, "Charlie"s}};
                require_true(engine.create("clients"s, acme).has_value());
                require_true(engine.create("clients"s, other).has_value());
                require_true(engine.create("clients"s, missing).has_value());

                const auto negated_eq = parse_filter("not Customer eq 'Acme'"sv);
                const auto negated_eq_docs =
                    read_with_parsed_filter(engine, "clients"s, object{}, negated_eq);
                const auto negated_conflict = parse_filter(
                    "not (Customer eq 'Acme' and Customer/Country eq 'USA')"sv);
                const auto negated_conflict_docs =
                    read_with_parsed_filter(engine, "clients"s, object{}, negated_conflict);

                then("Both not-filters return every document") = [=]()
                {
                    require_true(negated_eq_docs.is_array());
                    require_eq(negated_eq_docs.get<object::array>().size(), 3u);
                    require_true(negated_conflict_docs.is_array());
                    require_eq(negated_conflict_docs.get<object::array>().size(), 3u);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };
        };
    };

    scenario("$apply groupby and aggregate parsing and execution, [yardb]") = []
    {
        given("A groupby((status),aggregate(amount with sum as Total)) expression") = []
        {
            when("Parsing the $apply string") = []
            {
                const auto pipeline = parse_apply(
                    "groupby((status),aggregate(amount with sum as Total))"sv);

                then("Group field and sum aggregate are extracted") = [pipeline]
                {
                    require_eq(pipeline.steps.size(), 1u);
                    require_eq(
                        static_cast<int>(pipeline.steps[0].kind),
                        static_cast<int>(apply_step_kind::aggregate));
                    const auto& query = pipeline.steps[0].aggregate;
                    require_eq(query.group_fields.size(), 1u);
                    require_eq(query.group_fields[0], "status"s);
                    require_eq(query.aggregates.size(), 1u);
                    require_eq(query.aggregates[0].field, "amount"s);
                    require_eq(query.aggregates[0].alias, "Total"s);
                    require_eq(
                        static_cast<int>(query.aggregates[0].method),
                        static_cast<int>(aggregate_method::sum));
                };
            };
        };

        given("Documents with status and amount") = []
        {
            when("Applying groupby sum") = []
            {
                auto docs = object{object::array{
                    object{{"status"s, "active"s}, {"amount"s, 10}},
                    object{{"status"s, "active"s}, {"amount"s, 5}},
                    object{{"status"s, "pending"s}, {"amount"s, 7}},
                    object{{"status"s, "pending"s}, {"amount"s, 3}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((status),aggregate(amount with sum as Total))"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("Each status has the summed Total") = [result]
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 2u);

                    auto totals = std::map<string, integer_type>{};
                    for(const auto& row : rows)
                    {
                        totals[row["status"s].get<string>()] =
                            static_cast<integer_type>(row["Total"s]);
                    }
                    require_eq(totals["active"s], 15);
                    require_eq(totals["pending"s], 10);
                };
            };

            when("Grouping by mixed integer and floating JSON numbers") = []
            {
                // JSON `1` stores as integer_type; `1.0` as number_type.
                // Splitting them under groupby disagrees with $filter/`match`
                // (primitive_equal) and under-counts per-group aggregates.
                auto docs = object{object::array{
                    object{{"region"s, static_cast<integer_type>(1)}, {"amount"s, 100}},
                    object{{"region"s, 1.0}, {"amount"s, 50}},
                    object{{"region"s, static_cast<integer_type>(2)}, {"amount"s, 7}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((region),aggregate(amount with sum as Total))"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("1 and 1.0 form one group with summed Total") = [result]
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 2u);

                    auto totals = std::map<integer_type, integer_type>{};
                    for(const auto& row : rows)
                    {
                        const auto region = [&]()
                        {
                            if(row["region"s].is_integer())
                                return static_cast<integer_type>(row["region"s]);
                            return static_cast<integer_type>(
                                static_cast<number_type>(row["region"s]));
                        }();
                        totals[region] = static_cast<integer_type>(row["Total"s]);
                    }
                    require_eq(totals[1], 150);
                    require_eq(totals[2], 7);
                };
            };

            when("Grouping by large integer and scientific JSON numbers") = []
            {
                // Outside ±2^53 the safe-mantissa int64 path no longer applies.
                // 10^16 is still exact in double, and primitive_equal treats the
                // integer_type digit form and number_type `1e+16` as equal — so
                // groupby must not split them into under-counted aggregates.
                constexpr auto large = static_cast<integer_type>(10000000000000000LL); // 10^16
                constexpr auto past_mantissa =
                    static_cast<integer_type>(9007199254740994LL); // 2^53+2, exact in double
                auto docs = object{object::array{
                    object{{"region"s, large}, {"amount"s, 100}},
                    object{{"region"s, 1e+16}, {"amount"s, 50}},
                    object{{"region"s, past_mantissa}, {"amount"s, 7}},
                    object{{"region"s, 9007199254740994.0}, {"amount"s, 3}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((region),aggregate(amount with sum as Total))"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("matching int/float forms beyond 2^53 form one group each") = [result, large, past_mantissa]
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 2u);

                    auto totals = std::map<integer_type, integer_type>{};
                    for(const auto& row : rows)
                    {
                        const auto region = [&]()
                        {
                            if(row["region"s].is_integer())
                                return static_cast<integer_type>(row["region"s]);
                            return static_cast<integer_type>(
                                static_cast<number_type>(row["region"s]));
                        }();
                        totals[region] = static_cast<integer_type>(row["Total"s]);
                    }
                    require_eq(totals[large], 150);
                    require_eq(totals[past_mantissa], 10);
                };
            };

            when("Grouping by object-valued keys is rejected") = []
            {
                // Distinct object keys previously shared one "\0other" bucket and
                // returned a single combined Total as if they were one group.
                auto docs = object{object::array{
                    object{
                        {"meta"s, object{{"region"s, "US"s}}},
                        {"amount"s, 100}},
                    object{
                        {"meta"s, object{{"region"s, "EU"s}}},
                        {"amount"s, 50}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((meta),aggregate(amount with sum as Total))"sv);

                then("apply_aggregation throws rather than merging groups") = [=]
                {
                    auto threw = false;
                    try
                    {
                        std::ignore = apply_aggregation(docs, pipeline.steps[0].aggregate);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        threw = true;
                        require_true(std::string_view{e.what()}.contains("primitive"sv));
                    }
                    require_true(threw);
                };
            };

            when("Grouping by array-valued keys is rejected") = []
            {
                auto docs = object{object::array{
                    object{{"tags"s, object{object::array{object{"a"s}}}}, {"amount"s, 10}},
                    object{{"tags"s, object{object::array{object{"b"s}}}}, {"amount"s, 20}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((tags),aggregate(amount with sum as Total))"sv);

                then("apply_aggregation throws rather than merging groups") = [=]
                {
                    auto threw = false;
                    try
                    {
                        std::ignore = apply_aggregation(docs, pipeline.steps[0].aggregate);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        threw = true;
                        require_true(std::string_view{e.what()}.contains("array"sv));
                    }
                    require_true(threw);
                };
            };

            when("Applying whole-set aggregate without groupby") = []
            {
                auto docs = object{object::array{
                    object{{"amount"s, 10}},
                    object{{"amount"s, 5}},
                }};
                const auto pipeline = parse_apply("aggregate(amount with sum as Total)"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("One row with the grand total") = [result]
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 1u);
                    require_eq(static_cast<integer_type>(rows[0]["Total"s]), 15);
                };
            };

            when("Aggregating int64 values beyond the double mantissa") = []
            {
                // 2^53 + 1 cannot be represented exactly in IEEE-754 double.
                // Routing sums through double silently drops the +1 and still
                // emits an integer — wrong Totals for large counters / IDs.
                constexpr auto large = static_cast<integer_type>(9007199254740992LL + 1); // 2^53+1
                auto docs = object{object::array{
                    object{{"amount"s, large}},
                    object{{"amount"s, static_cast<integer_type>(1)}},
                }};
                const auto sum_query = parse_apply("aggregate(amount with sum as Total)"sv);
                const auto max_query = parse_apply("aggregate(amount with max as Peak)"sv);
                const auto sum_result = apply_aggregation(docs, sum_query.steps[0].aggregate);
                const auto max_result = apply_aggregation(docs, max_query.steps[0].aggregate);

                then("sum and max keep exact int64 results") = [=]
                {
                    require_true(sum_result.is_array());
                    require_true(max_result.is_array());
                    const auto& sum_rows = sum_result.get<object::array>();
                    const auto& max_rows = max_result.get<object::array>();
                    require_eq(sum_rows.size(), 1u);
                    require_eq(max_rows.size(), 1u);
                    require_true(sum_rows[0]["Total"s].is_integer());
                    require_true(max_rows[0]["Peak"s].is_integer());
                    require_eq(
                        static_cast<integer_type>(sum_rows[0]["Total"s]),
                        large + 1);
                    require_eq(
                        static_cast<integer_type>(max_rows[0]["Peak"s]),
                        large);
                };
            };

            when("Summing two 2^62 amounts that reach 2^63") = []
            {
                // 2^62 + 2^62 = 2^63. As a double that is exact, but casting
                // 2^63 back to int64 is undefined (often wraps to INT64_MIN).
                constexpr auto half = static_cast<integer_type>(4611686018427387904LL); // 2^62
                auto docs = object{object::array{
                    object{{"amount"s, half}},
                    object{{"amount"s, half}},
                }};
                const auto pipeline = parse_apply("aggregate(amount with sum as Total)"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("Overflowed int64 sum is not wrapped to a negative integer") = [result]
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 1u);
                    require_false(rows[0]["Total"s].is_integer());
                    require_true(rows[0]["Total"s].is_number());
                    const auto total = static_cast<double>(
                        static_cast<number_type>(rows[0]["Total"s]));
                    require_true(total > 0.0);
                };
            };

            when("Min after int64 sum overflow still sees later values") = []
            {
                // INT64_MAX + 1 overflows the running sum; a following smaller
                // value must still win min (int_min must not freeze at overflow).
                constexpr auto max_i = std::numeric_limits<integer_type>::max();
                auto docs = object{object::array{
                    object{{"amount"s, max_i}},
                    object{{"amount"s, static_cast<integer_type>(1)}},
                    object{{"amount"s, static_cast<integer_type>(-100)}},
                }};
                const auto pipeline = parse_apply("aggregate(amount with min as Floor)"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("Min is the true minimum including post-overflow values") = [result]
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 1u);
                    require_true(rows[0]["Floor"s].is_integer());
                    require_eq(static_cast<integer_type>(rows[0]["Floor"s]), -100);
                };
            };

            when("Non-integral average of large integers uses exact int sum") = []
            {
                // 2^53+1 is not exact in double. Two copies plus 1: exact int
                // sum is not divisible by 3, so average must not fall back to
                // the corrupted double accumulator.
                constexpr auto large = static_cast<integer_type>(9007199254740992LL + 1); // 2^53+1
                auto docs = object{object::array{
                    object{{"amount"s, large}},
                    object{{"amount"s, large}},
                    object{{"amount"s, static_cast<integer_type>(1)}},
                }};
                const auto pipeline = parse_apply("aggregate(amount with average as Avg)"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("Average matches quot + rem/count from int64 sum") = [result]
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 1u);
                    const auto avg = static_cast<double>(
                        static_cast<number_type>(rows[0]["Avg"s]));
                    // (2*(2^53+1) + 1) / 3 = 6004799503160662 + 1/3
                    constexpr auto expected = 6004799503160662.0 + 1.0 / 3.0;
                    require_true(std::abs(avg - expected) < 1e-6);
                };
            };
        };

        given("An engine-backed collection") = []
        {
            const auto test_file = "./odata_apply_engine.db"s;
            when("Reading with $apply via read_with_apply") = [test_file]
            {
                std::remove(test_file.c_str());
                std::remove((test_file + ".pid").c_str());

                auto engine = yar::db::engine{test_file};
                auto a = object{{"status"s, "active"s}, {"amount"s, 20}};
                auto b = object{{"status"s, "active"s}, {"amount"s, 22}};
                auto c = object{{"status"s, "vip"s}, {"amount"s, 8}};
                require_true(engine.create("orders"s, a).has_value());
                require_true(engine.create("orders"s, b).has_value());
                require_true(engine.create("orders"s, c).has_value());

                const auto pipeline = parse_apply(
                    "groupby((status),aggregate(amount with sum as Total))"sv);
                // Sibling $filter runs after $apply (OData Aggregation). Pre-filter
                // with amount gt 10 would miss source rows — use pipeline filter(...).
                const auto filter = parse_filter("Total gt 40"sv);
                const auto result = read_with_apply(engine, "orders"s, pipeline, filter);

                then("Sibling $filter runs after aggregation") = [=]()
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 1u);
                    require_eq(rows[0]["status"s].get<string>(), "active"s);
                    require_eq(static_cast<integer_type>(rows[0]["Total"s]), 42);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };
        };
    };

    scenario("$apply multi-key groupby, [yardb]") = []
    {
        given("A groupby((country,status),aggregate(...)) expression") = []
        {
            when("Parsing a two-field group list") = []
            {
                const auto pipeline = parse_apply(
                    "groupby((country,status),aggregate(amount with sum as Total))"sv);

                then("Both fields and the sum aggregate are extracted") = [pipeline]
                {
                    require_eq(pipeline.steps.size(), 1u);
                    const auto& query = pipeline.steps[0].aggregate;
                    require_eq(query.group_fields.size(), 2u);
                    require_eq(query.group_fields[0], "country"s);
                    require_eq(query.group_fields[1], "status"s);
                    require_eq(query.aggregates.size(), 1u);
                    require_eq(query.aggregates[0].field, "amount"s);
                    require_eq(query.aggregates[0].alias, "Total"s);
                    require_eq(
                        static_cast<int>(query.aggregates[0].method),
                        static_cast<int>(aggregate_method::sum));
                };
            };

            when("Parsing spaces around the group names") = []
            {
                const auto pipeline = parse_apply(
                    "groupby(( country , status ),aggregate($count as Count))"sv);

                then("The names are trimmed and the method is count") = [pipeline]
                {
                    const auto& query = pipeline.steps[0].aggregate;
                    require_eq(query.group_fields.size(), 2u);
                    require_eq(query.group_fields[0], "country"s);
                    require_eq(query.group_fields[1], "status"s);
                    require_true(query.aggregates[0].field.empty());
                    require_eq(query.aggregates[0].alias, "Count"s);
                    require_eq(
                        static_cast<int>(query.aggregates[0].method),
                        static_cast<int>(aggregate_method::count));
                };
            };

            when("Parsing three grouping properties and no aggregate") = []
            {
                const auto pipeline = parse_apply("groupby((country,status,channel))"sv);

                then("The group list is kept and there is no aggregate") = [pipeline]
                {
                    const auto& query = pipeline.steps[0].aggregate;
                    require_eq(query.group_fields.size(), 3u);
                    require_eq(query.group_fields[0], "country"s);
                    require_eq(query.group_fields[1], "status"s);
                    require_eq(query.group_fields[2], "channel"s);
                    require_true(query.aggregates.empty());
                };
            };
        };

        given("Documents with country, status, and amount") = []
        {
            auto label = [](const object& value) -> string
            {
                if(value.is_null())
                    return "null"s;
                if(value.is_boolean())
                    return static_cast<bool>(value) ? "true"s : "false"s;
                if(value.is_string())
                    return value.get<string>();
                if(value.is_integer())
                    return std::to_string(static_cast<integer_type>(value));
                return std::to_string(static_cast<double>(static_cast<number_type>(value)));
            };

            when("Applying a two-field groupby sum") = [=]
            {
                auto docs = object{object::array{
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"amount"s, 10}},
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"amount"s, 5}},
                    object{{"country"s, "FI"s}, {"status"s, "pending"s}, {"amount"s, 7}},
                    object{{"country"s, "SE"s}, {"status"s, "active"s}, {"amount"s, 3}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((country,status),aggregate(amount with sum as Total))"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("Each country and status pair has its own Total") = [=]
                {
                    require_true(result.is_array());
                    auto totals = std::map<string, integer_type>{};
                    for(const auto& row : result.get<object::array>())
                    {
                        require_eq(row.size(), 3u);
                        require_false(row.has("_id"s));
                        const auto key = label(row["country"s]) + "|"s + label(row["status"s]);
                        totals[key] = static_cast<integer_type>(row["Total"s]);
                    }
                    require_eq(totals.size(), 3u);
                    require_eq(totals["FI|active"s], 15);
                    require_eq(totals["FI|pending"s], 7);
                    require_eq(totals["SE|active"s], 3);
                };
            };

            when("A grouping property is missing or JSON null") = [=]
            {
                auto explicit_null = object{{"status"s, "active"s}, {"amount"s, 4}};
                explicit_null["country"s] = nullptr;
                auto docs = object{object::array{
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"amount"s, 10}},
                    object{{"status"s, "active"s}, {"amount"s, 1}},
                    explicit_null,
                    object{{"country"s, "FI"s}, {"amount"s, 8}},
                    object{{"amount"s, 2}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((country,status),aggregate(amount with sum as Total))"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("Each null column is its own group and null matches missing") = [=]
                {
                    auto totals = std::map<string, integer_type>{};
                    for(const auto& row : result.get<object::array>())
                    {
                        const auto key = label(row["country"s]) + "|"s + label(row["status"s]);
                        totals[key] = static_cast<integer_type>(row["Total"s]);
                    }
                    require_eq(totals.size(), 4u);
                    require_eq(totals["FI|active"s], 10);
                    require_eq(totals["null|active"s], 5);
                    require_eq(totals["FI|null"s], 8);
                    require_eq(totals["null|null"s], 2);
                };
            };

            when("One key mixes integer and floating JSON numbers") = [=]
            {
                auto docs = object{object::array{
                    object{
                        {"region"s, static_cast<integer_type>(1)},
                        {"status"s, "active"s},
                        {"amount"s, 100}},
                    object{{"region"s, 1.0}, {"status"s, "active"s}, {"amount"s, 50}},
                    object{
                        {"region"s, static_cast<integer_type>(1)},
                        {"status"s, "pending"s},
                        {"amount"s, 7}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((region,status),aggregate(amount with sum as Total))"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("1 and 1.0 share a group only when the other key matches") = [=]
                {
                    auto totals = std::map<string, integer_type>{};
                    for(const auto& row : result.get<object::array>())
                    {
                        const auto key = label(row["region"s]) + "|"s + label(row["status"s]);
                        totals[key] = static_cast<integer_type>(row["Total"s]);
                    }
                    require_eq(totals.size(), 2u);
                    require_eq(totals["1|active"s], 150);
                    require_eq(totals["1|pending"s], 7);
                };
            };

            when("Applying min, max, and average on the same pairs") = [=]
            {
                auto docs = object{object::array{
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"amount"s, 10}},
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"amount"s, 4}},
                    object{{"country"s, "SE"s}, {"status"s, "active"s}, {"amount"s, 3}},
                }};
                const auto min_query = parse_apply(
                    "groupby((country,status),aggregate(amount with min as Floor))"sv);
                const auto max_query = parse_apply(
                    "groupby((country,status),aggregate(amount with max as Peak))"sv);
                const auto avg_query = parse_apply(
                    "groupby((country,status),aggregate(amount with average as Avg))"sv);
                const auto floors = apply_aggregation(docs, min_query.steps[0].aggregate);
                const auto peaks = apply_aggregation(docs, max_query.steps[0].aggregate);
                const auto avgs = apply_aggregation(docs, avg_query.steps[0].aggregate);

                then("Each method reduces the pair, not a single field") = [=]
                {
                    auto floor_of = std::map<string, integer_type>{};
                    auto peak_of = std::map<string, integer_type>{};
                    auto avg_of = std::map<string, integer_type>{};
                    for(const auto& row : floors.get<object::array>())
                        floor_of[label(row["country"s])] = static_cast<integer_type>(row["Floor"s]);
                    for(const auto& row : peaks.get<object::array>())
                        peak_of[label(row["country"s])] = static_cast<integer_type>(row["Peak"s]);
                    for(const auto& row : avgs.get<object::array>())
                        avg_of[label(row["country"s])] = static_cast<integer_type>(row["Avg"s]);
                    require_eq(floor_of["FI"s], 4);
                    require_eq(peak_of["FI"s], 10);
                    require_eq(avg_of["FI"s], 7);
                    require_eq(floor_of["SE"s], 3);
                    require_eq(peak_of["SE"s], 3);
                    require_eq(avg_of["SE"s], 3);
                };
            };

            when("Counting instances the numeric aggregates would skip") = [=]
            {
                auto docs = object{object::array{
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"amount"s, 10}},
                    object{{"country"s, "FI"s}, {"status"s, "active"s}},
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"amount"s, "n/a"s}},
                    object{{"country"s, "FI"s}, {"status"s, "pending"s}, {"amount"s, 1}},
                    object{{"status"s, "active"s}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((country,status),aggregate($count as Count))"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("Every row in the pair counts, including a null column") = [=]
                {
                    auto counts = std::map<string, integer_type>{};
                    for(const auto& row : result.get<object::array>())
                    {
                        require_true(row["Count"s].is_integer());
                        const auto key = label(row["country"s]) + "|"s + label(row["status"s]);
                        counts[key] = static_cast<integer_type>(row["Count"s]);
                    }
                    require_eq(counts["FI|active"s], 3);
                    require_eq(counts["FI|pending"s], 1);
                    require_eq(counts["null|active"s], 1);
                };
            };

            when("Grouping a boolean with a string") = [=]
            {
                auto docs = object{object::array{
                    object{{"flag"s, true}, {"status"s, "active"s}, {"amount"s, 2}},
                    object{{"flag"s, true}, {"status"s, "active"s}, {"amount"s, 3}},
                    object{{"flag"s, false}, {"status"s, "active"s}, {"amount"s, 4}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((flag,status),aggregate(amount with sum as Total))"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("true and false stay separate groups") = [=]
                {
                    auto totals = std::map<string, integer_type>{};
                    for(const auto& row : result.get<object::array>())
                        totals[label(row["flag"s])] = static_cast<integer_type>(row["Total"s]);
                    require_eq(totals.size(), 2u);
                    require_eq(totals["true"s], 5);
                    require_eq(totals["false"s], 4);
                };
            };

            when("Grouping three properties by $count") = [=]
            {
                auto docs = object{object::array{
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"channel"s, "web"s}},
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"channel"s, "web"s}},
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"channel"s, "store"s}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((country,status,channel),aggregate($count as Count))"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("The third property splits the pair") = [=]
                {
                    auto counts = std::map<string, integer_type>{};
                    for(const auto& row : result.get<object::array>())
                    {
                        require_eq(row.size(), 4u);
                        const auto key = label(row["country"s]) + "|"s
                            + label(row["status"s]) + "|"s + label(row["channel"s]);
                        counts[key] = static_cast<integer_type>(row["Count"s]);
                    }
                    require_eq(counts["FI|active|web"s], 2);
                    require_eq(counts["FI|active|store"s], 1);
                };
            };

            when("Omitting the aggregate") = [=]
            {
                auto docs = object{object::array{
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"amount"s, 10}},
                    object{{"country"s, "FI"s}, {"status"s, "active"s}, {"amount"s, 5}},
                    object{{"country"s, "SE"s}, {"status"s, "pending"s}, {"amount"s, 1}},
                }};
                const auto pipeline = parse_apply("groupby((country,status))"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("Each distinct tuple is one row of only those fields") = [=]
                {
                    require_eq(result.get<object::array>().size(), 2u);
                    auto seen = std::map<string, int>{};
                    for(const auto& row : result.get<object::array>())
                    {
                        require_eq(row.size(), 2u);
                        require_true(row.has("country"s));
                        require_true(row.has("status"s));
                        require_false(row.has("amount"s));
                        require_false(row.has("_id"s));
                        seen[label(row["country"s]) + "|"s + label(row["status"s])] += 1;
                    }
                    require_eq(seen["FI|active"s], 1);
                    require_eq(seen["SE|pending"s], 1);
                };
            };

            when("The input set is empty") = []
            {
                auto docs = object{object::array{}};
                const auto grouped = parse_apply(
                    "groupby((country,status),aggregate($count as Count))"sv);
                const auto distinct = parse_apply("groupby((country,status))"sv);
                const auto grouped_result = apply_aggregation(docs, grouped.steps[0].aggregate);
                const auto distinct_result = apply_aggregation(docs, distinct.steps[0].aggregate);

                then("Both forms return an empty array") = [=]
                {
                    require_eq(grouped_result.get<object::array>().size(), 0u);
                    require_eq(distinct_result.get<object::array>().size(), 0u);
                };
            };

            when("An object or array is any grouping property") = []
            {
                auto object_key = object{object::array{
                    object{
                        {"country"s, "FI"s},
                        {"status"s, object{{"code"s, "active"s}}},
                        {"amount"s, 10}},
                    object{
                        {"country"s, "FI"s},
                        {"status"s, object{{"code"s, "pending"s}}},
                        {"amount"s, 4}},
                }};
                auto array_key = object{object::array{
                    object{
                        {"country"s, "FI"s},
                        {"tags"s, object{object::array{object{"a"s}}}},
                        {"amount"s, 10}},
                }};
                const auto object_query = parse_apply(
                    "groupby((country,status),aggregate(amount with sum as Total))"sv);
                const auto array_query = parse_apply(
                    "groupby((country,tags),aggregate(amount with sum as Total))"sv);

                then("The second key is rejected rather than merged") = [=]
                {
                    auto object_threw = false;
                    try
                    {
                        std::ignore = apply_aggregation(
                            object_key, object_query.steps[0].aggregate);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        object_threw = true;
                        require_true(std::string_view{e.what()}.contains("primitive"sv));
                    }
                    require_true(object_threw);

                    auto array_threw = false;
                    try
                    {
                        std::ignore = apply_aggregation(
                            array_key, array_query.steps[0].aggregate);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        array_threw = true;
                        require_true(std::string_view{e.what()}.contains("array"sv));
                    }
                    require_true(array_threw);
                };
            };
        };

        given("A filter then a multi-key groupby") = []
        {
            when("Executing filter(status eq 'active')/groupby((country,channel))") = []
            {
                auto docs = object{object::array{
                    object{
                        {"status"s, "active"s},
                        {"country"s, "FI"s},
                        {"channel"s, "web"s},
                        {"amount"s, 10}},
                    object{
                        {"status"s, "active"s},
                        {"country"s, "FI"s},
                        {"channel"s, "web"s},
                        {"amount"s, 5}},
                    object{
                        {"status"s, "pending"s},
                        {"country"s, "FI"s},
                        {"channel"s, "web"s},
                        {"amount"s, 100}},
                    object{
                        {"status"s, "active"s},
                        {"country"s, "SE"s},
                        {"channel"s, "store"s},
                        {"amount"s, 7}},
                }};
                const auto pipeline = parse_apply(
                    "filter(status eq 'active')/groupby((country,channel),aggregate(amount with sum as Total))"sv);
                const auto result = execute_apply_pipeline(docs, pipeline);

                then("Pending rows are dropped before the tuple is grouped") = [result]
                {
                    auto totals = std::map<string, integer_type>{};
                    for(const auto& row : result.get<object::array>())
                    {
                        const auto key = row["country"s].get<string>()
                            + "|"s + row["channel"s].get<string>();
                        totals[key] = static_cast<integer_type>(row["Total"s]);
                    }
                    require_eq(totals.size(), 2u);
                    require_eq(totals["FI|web"s], 15);
                    require_eq(totals["SE|store"s], 7);
                };
            };
        };

        given("A malformed multi-key groupby") = []
        {
            when("The group list or what follows it is not allowed") = []
            {
                auto rejects = [](std::string_view expr, std::string_view snippet)
                {
                    auto threw = false;
                    try
                    {
                        std::ignore = parse_apply(expr);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        threw = true;
                        require_true(std::string{e.what()}.contains(std::string{snippet}));
                    }
                    require_true(threw);
                };

                then("An empty, repeated, or nested name is rejected") = [=]
                {
                    rejects("groupby(())"sv, "empty"sv);
                    rejects("groupby((,))"sv, "empty"sv);
                    rejects("groupby((country,))"sv, "empty"sv);
                    rejects("groupby((,country))"sv, "empty"sv);
                    rejects("groupby((country,country))"sv, "more than once"sv);
                    rejects("groupby((Customer/Country,status))"sv, "nested"sv);
                };

                then("The aggregate alias cannot be _id") = [=]
                {
                    rejects(
                        "groupby((country,status),aggregate($count as _id))"sv,
                        "_id"sv);
                    rejects(
                        "groupby((country,status),aggregate(amount with sum as _id))"sv,
                        "_id"sv);
                };

                then("A transformation after the group list is rejected") = [=]
                {
                    rejects(
                        "groupby((country,status),filter(status eq 'active'))"sv,
                        "transformation"sv);
                    rejects(
                        "groupby((country,status))/aggregate(amount with sum as Total)"sv,
                        "final"sv);
                    rejects(
                        "groupby((country,status),aggregate(amount with sum as Total))/filter(Total gt 1)"sv,
                        "final"sv);
                };
            };
        };
    };

    scenario("$apply filter/compute pipeline and $compute, [yardb]") = []
    {
        given("A filter(...)/groupby(...) expression") = []
        {
            when("Parsing the pipeline") = []
            {
                const auto pipeline = parse_apply(
                    "filter(status eq 'active')/groupby((country),aggregate(amount with sum as Total))"sv);

                then("Filter and aggregate steps are present") = [pipeline]
                {
                    require_eq(pipeline.steps.size(), 2u);
                    require_eq(
                        static_cast<int>(pipeline.steps[0].kind),
                        static_cast<int>(apply_step_kind::filter));
                    require_false(pipeline.steps[0].filter.has_or());
                    require_true(pipeline.steps[0].filter.and_selector.has("status"s));
                    require_eq(
                        static_cast<int>(pipeline.steps[1].kind),
                        static_cast<int>(apply_step_kind::aggregate));
                    require_eq(pipeline.steps[1].aggregate.group_fields[0], "country"s);
                };
            };

            when("Executing filter then groupby") = []
            {
                auto docs = object{object::array{
                    object{{"status"s, "active"s}, {"country"s, "US"s}, {"amount"s, 10}},
                    object{{"status"s, "active"s}, {"country"s, "US"s}, {"amount"s, 5}},
                    object{{"status"s, "pending"s}, {"country"s, "US"s}, {"amount"s, 100}},
                    object{{"status"s, "active"s}, {"country"s, "UK"s}, {"amount"s, 7}},
                }};
                const auto pipeline = parse_apply(
                    "filter(status eq 'active')/groupby((country),aggregate(amount with sum as Total))"sv);
                const auto result = execute_apply_pipeline(docs, pipeline);

                then("Only active rows are aggregated by country") = [result]
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 2u);
                    auto totals = std::map<string, integer_type>{};
                    for(const auto& row : rows)
                        totals[row["country"s].get<string>()] =
                            static_cast<integer_type>(row["Total"s]);
                    require_eq(totals["US"s], 15);
                    require_eq(totals["UK"s], 7);
                };
            };
        };

        given("A compute(...)/aggregate(...) expression") = []
        {
            when("Computing line totals then summing") = []
            {
                auto docs = object{object::array{
                    object{{"Price"s, 10}, {"Qty"s, 2}},
                    object{{"Price"s, 3}, {"Qty"s, 4}},
                }};
                const auto pipeline = parse_apply(
                    "compute(Price mul Qty as LineTotal)/aggregate(LineTotal with sum as Revenue)"sv);
                const auto result = execute_apply_pipeline(docs, pipeline);

                then("Revenue is the sum of Price*Qty") = [result]
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 1u);
                    require_eq(static_cast<integer_type>(rows[0]["Revenue"s]), 32);
                };
            };
        };

        given("Standalone $compute clauses") = []
        {
            when("Parsing and applying Price mul Qty as LineTotal") = []
            {
                const auto clauses = parse_compute("Price mul Qty as LineTotal"sv);
                auto docs = object{object::array{
                    object{{"_id"s, 1ll}, {"Price"s, 5}, {"Qty"s, 3}},
                    object{{"_id"s, 2ll}, {"Price"s, 2}, {"Qty"s, 0}},
                    object{{"_id"s, 3ll}, {"Price"s, 4}}, // missing Qty → null
                }};
                const auto result = apply_compute(docs, clauses);

                then("LineTotal is projected on each row") = [result]
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 3u);
                    require_eq(static_cast<integer_type>(rows[0]["LineTotal"s]), 15);
                    require_eq(static_cast<integer_type>(rows[1]["LineTotal"s]), 0);
                    require_true(rows[2]["LineTotal"s].is_null());
                };
            };

            when("Dividing by zero yields null") = []
            {
                const auto clauses = parse_compute("Price div Qty as Unit"sv);
                auto docs = object{object::array{
                    object{{"Price"s, 10}, {"Qty"s, 0}},
                }};
                const auto result = apply_compute(docs, clauses);

                then("Unit is null") = [result]
                {
                    require_true(result.get<object::array>()[0]["Unit"s].is_null());
                };
            };

            when("A later clause uses an alias from an earlier clause") = []
            {
                const auto clauses = parse_compute(
                    "Price mul Qty as LineTotal, LineTotal mul Tax as Gross"sv);
                auto docs = object{object::array{
                    object{{"Price"s, 10}, {"Qty"s, 2}, {"Tax"s, 3}},
                }};
                const auto result = apply_compute(docs, clauses);

                then("Gross is LineTotal times Tax") = [result]
                {
                    const auto& row = result.get<object::array>()[0];
                    require_true(row["LineTotal"s].is_integer());
                    require_true(row["Gross"s].is_integer());
                    require_eq(static_cast<integer_type>(row["LineTotal"s]), 20);
                    require_eq(static_cast<integer_type>(row["Gross"s]), 60);
                };
            };

            when("Compute alias _id is rejected") = []
            {
                then("parse_compute throws") = []
                {
                    auto threw = false;
                    try
                    {
                        std::ignore = parse_compute("Price mul Qty as _id"sv);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        threw = true;
                        require_true(std::string{e.what()}.contains("_id"s));
                    }
                    require_true(threw);
                };
            };
        };

        given("Malformed filter(...) with trailing OR outside the call") = []
        {
            when("Parsing filter(a) or (b)/groupby(...)") = []
            {
                // Naive ends_with(')') + strip treated the final ')' of the
                // trailing OR as the filter closer and silently produced a
                // filter that matched nothing (200 + []).
                then("parse_apply rejects trailing content after filter(...)") = []
                {
                    auto threw = false;
                    try
                    {
                        std::ignore = parse_apply(
                            "filter(status eq 'active') or (status eq 'pending')/groupby((country),aggregate(amount with sum as Total))"sv);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        threw = true;
                        require_true(std::string{e.what()}.contains("Trailing"s));
                    }
                    require_true(threw);
                };
            };
        };

        given("Parenthesized OR inside filter(...)") = []
        {
            when("Parsing a balanced filter with nested parens") = []
            {
                const auto pipeline = parse_apply(
                    "filter((status eq 'active') or (status eq 'pending'))/groupby((country),aggregate(amount with sum as Total))"sv);

                then("Filter OR branches are preserved") = [pipeline]
                {
                    require_eq(pipeline.steps.size(), 2u);
                    require_eq(
                        static_cast<int>(pipeline.steps[0].kind),
                        static_cast<int>(apply_step_kind::filter));
                    require_true(pipeline.steps[0].filter.has_or());
                    require_eq(pipeline.steps[0].filter.or_branches.size(), 2u);
                };
            };
        };

        given("aggregate($count as Alias)") = []
        {
            when("Parsing a whole-set $count") = []
            {
                const auto pipeline = parse_apply("aggregate($count as Total)"sv);

                then("The clause is a count with no source field") = [pipeline]
                {
                    require_eq(pipeline.steps.size(), 1u);
                    const auto& query = pipeline.steps[0].aggregate;
                    require_true(query.group_fields.empty());
                    require_eq(query.aggregates.size(), 1u);
                    require_true(query.aggregates[0].field.empty());
                    require_eq(query.aggregates[0].alias, "Total"s);
                    require_eq(
                        static_cast<int>(query.aggregates[0].method),
                        static_cast<int>(aggregate_method::count));
                };
            };

            when("Parsing groupby((status),aggregate($count as Count))") = []
            {
                const auto pipeline = parse_apply(
                    "groupby((status),aggregate($count as Count))"sv);

                then("The group field and count alias are extracted") = [pipeline]
                {
                    const auto& query = pipeline.steps[0].aggregate;
                    require_eq(query.group_fields.size(), 1u);
                    require_eq(query.group_fields[0], "status"s);
                    require_eq(query.aggregates.size(), 1u);
                    require_true(query.aggregates[0].field.empty());
                    require_eq(query.aggregates[0].alias, "Count"s);
                    require_eq(
                        static_cast<int>(query.aggregates[0].method),
                        static_cast<int>(aggregate_method::count));
                };
            };

            when("Counting every instance, including rows sum would skip") = []
            {
                auto null_amount = object{{"status"s, "pending"s}};
                null_amount["amount"s] = nullptr;
                auto docs = object{object::array{
                    object{{"status"s, "active"s}, {"amount"s, 10}},
                    object{{"status"s, "active"s}},
                    object{{"status"s, "pending"s}, {"amount"s, "n/a"s}},
                    null_amount,
                    object{{"name"s, "bare"s}},
                }};
                const auto pipeline = parse_apply("aggregate($count as Total)"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("Total is the number of input rows") = [result]
                {
                    require_true(result.is_array());
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 1u);
                    require_true(rows[0]["Total"s].is_integer());
                    require_eq(static_cast<integer_type>(rows[0]["Total"s]), 5);
                };
            };

            when("Grouping by status") = []
            {
                auto docs = object{object::array{
                    object{{"status"s, "active"s}, {"amount"s, 10}},
                    object{{"status"s, "active"s}},
                    object{{"status"s, "pending"s}, {"amount"s, "n/a"s}},
                    object{{"name"s, "bare"s}},
                }};
                const auto pipeline = parse_apply(
                    "groupby((status),aggregate($count as Count))"sv);
                const auto result = apply_aggregation(docs, pipeline.steps[0].aggregate);

                then("Each group counts its instances, and a missing key is null") = [result]
                {
                    require_true(result.is_array());
                    auto counts = std::map<string, integer_type>{};
                    auto nulls = integer_type{0};
                    for(const auto& row : result.get<object::array>())
                    {
                        require_true(row["Count"s].is_integer());
                        if(row["status"s].is_null())
                            nulls += static_cast<integer_type>(row["Count"s]);
                        else
                            counts[row["status"s].get<string>()] =
                                static_cast<integer_type>(row["Count"s]);
                    }
                    require_eq(counts["active"s], 2);
                    require_eq(counts["pending"s], 1);
                    require_eq(nulls, 1);
                };
            };

            when("The input set is empty") = []
            {
                auto docs = object{object::array{}};
                const auto whole = parse_apply("aggregate($count as Total)"sv);
                const auto grouped = parse_apply(
                    "groupby((status),aggregate($count as Count))"sv);
                const auto whole_result = apply_aggregation(docs, whole.steps[0].aggregate);
                const auto grouped_result = apply_aggregation(docs, grouped.steps[0].aggregate);

                then("Whole-set $count is 0 and groupby has no rows") = [=]
                {
                    const auto& rows = whole_result.get<object::array>();
                    require_eq(rows.size(), 1u);
                    require_true(rows[0]["Total"s].is_integer());
                    require_eq(static_cast<integer_type>(rows[0]["Total"s]), 0);
                    require_eq(grouped_result.get<object::array>().size(), 0u);
                };
            };

            when("A pipeline filter narrows the set first") = []
            {
                auto docs = object{object::array{
                    object{{"status"s, "active"s}},
                    object{{"status"s, "active"s}},
                    object{{"status"s, "pending"s}},
                }};
                const auto pipeline = parse_apply(
                    "filter(status eq 'active')/aggregate($count as Active)"sv);
                const auto result = execute_apply_pipeline(docs, pipeline);

                then("Only the filtered rows are counted") = [result]
                {
                    const auto& rows = result.get<object::array>();
                    require_eq(rows.size(), 1u);
                    require_eq(static_cast<integer_type>(rows[0]["Active"s]), 2);
                };
            };

            when("The alias is _id or the syntax is incomplete") = []
            {
                then("parse_apply rejects $count as _id") = []
                {
                    auto threw = false;
                    try
                    {
                        std::ignore = parse_apply("aggregate($count as _id)"sv);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        threw = true;
                        require_true(std::string{e.what()}.contains("_id"s));
                    }
                    require_true(threw);
                };

                then("parse_apply rejects aggregate($count) without an alias") = []
                {
                    auto threw = false;
                    try
                    {
                        std::ignore = parse_apply("aggregate($count)"sv);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        threw = true;
                        require_true(std::string{e.what()}.contains("$count as"s));
                    }
                    require_true(threw);
                };

                then("parse_apply rejects an empty $count alias") = []
                {
                    auto threw = false;
                    try
                    {
                        std::ignore = parse_apply("aggregate($count as)"sv);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        threw = true;
                        require_true(std::string{e.what()}.contains("empty"s));
                    }
                    require_true(threw);
                };

                then("parse_apply rejects $count used as a with-method") = []
                {
                    auto threw = false;
                    try
                    {
                        std::ignore = parse_apply("aggregate(amount with $count as Total)"sv);
                    }
                    catch(const std::invalid_argument& e)
                    {
                        threw = true;
                        require_true(std::string{e.what()}.contains("Unsupported"s));
                    }
                    require_true(threw);
                };
            };
        };
    };

    scenario("any matches an element inside an array, [yardb]") = []
    {
        const auto event_filter =
            "options/any(o: o/securitiesMovements/any(m: m/instrument eq 'FI0009000681'))"sv;

        const auto with_movement = json::parse(
            R"({"_id":1,"options":[{"securitiesMovements":[{"instrument":"OTHER"}]},{"securitiesMovements":[{"instrument":"FI0009000681"}]}]})"s);
        const auto without_movement = json::parse(
            R"({"_id":2,"options":[{"securitiesMovements":[{"instrument":"OTHER"}]}]})"s);
        const auto empty_options = json::parse(R"({"_id":3,"options":[]})"s);
        const auto missing_options = json::parse(R"({"_id":4,"underlying":"FI0009000681"})"s);
        const auto options_object = json::parse(
            R"({"_id":5,"options":{"securitiesMovements":[{"instrument":"FI0009000681"}]}})"s);

        given("Events with options and securities movements") = [=]
        {
            when("The movement ISIN is on the second option") = [=]
            {
                then("Only that event matches") = [=]
                {
                    const auto docs = object{object::array{
                        with_movement, without_movement, empty_options, missing_options, options_object}};
                    const auto matched = filter_documents_by_parsed(docs, parse_filter(event_filter));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 1u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 1);
                };
            };

            when("The same path has no any") = [=]
            {
                then("The array is not walked") = [=]
                {
                    const auto docs = object{object::array{with_movement}};
                    const auto matched = filter_documents_by_parsed(
                        docs,
                        parse_filter("options/securitiesMovements/instrument eq 'FI0009000681'"sv));
                    check_eq(matched.get<object::array>().size(), 0u);
                };
            };

            when("any is negated or combined with or") = [=]
            {
                then("not any keeps events without that ISIN") = [=]
                {
                    const auto docs = object{object::array{with_movement, without_movement, empty_options}};
                    const auto matched = filter_documents_by_parsed(
                        docs,
                        parse_filter(("not "s + std::string{event_filter})));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 2u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 2);
                    check_eq(static_cast<integer_type>(rows[1]["_id"s]), 3);
                };

                then("or underlying eq keeps either side") = [=]
                {
                    auto kept = json::parse(R"({"_id":6,"underlying":"KEEP"})"s);
                    const auto docs = object{object::array{without_movement, kept, with_movement}};
                    const auto matched = filter_documents_by_parsed(
                        docs,
                        parse_filter(("underlying eq 'KEEP' or "s + std::string{event_filter})));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 2u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 6);
                    check_eq(static_cast<integer_type>(rows[1]["_id"s]), 1);
                };
            };
        };

        given("any() and a primitive array") = []
        {
            when("The value is a non-empty array, empty, missing, or not an array") = []
            {
                then("any() is true only for a non-empty array") = []
                {
                    const auto docs = object{object::array{
                        json::parse(R"({"_id":1,"tags":["red"]})"s),
                        json::parse(R"({"_id":2,"tags":[]})"s),
                        json::parse(R"({"_id":3})"s),
                        json::parse(R"({"_id":4,"tags":"red"})"s)
                    }};
                    const auto matched = filter_documents_by_parsed(docs, parse_filter("tags/any()"sv));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 1u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 1);
                };
            };

            when("The member itself is compared") = []
            {
                then("tags/any(t: t eq 'red') matches the string") = []
                {
                    const auto docs = object{object::array{
                        json::parse(R"({"_id":1,"tags":["blue","red"]})"s),
                        json::parse(R"({"_id":2,"tags":["blue"]})"s)
                    }};
                    const auto matched = filter_documents_by_parsed(
                        docs, parse_filter("tags/any(t: t eq 'red')"sv));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 1u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 1);
                };

                then("Items/any(d:d/Quantity gt 100) matches one element") = []
                {
                    const auto docs = object{object::array{
                        json::parse(R"({"_id":1,"Items":[{"Quantity":50},{"Quantity":150}]})"s),
                        json::parse(R"({"_id":2,"Items":[{"Quantity":50}]})"s)
                    }};
                    const auto matched = filter_documents_by_parsed(
                        docs, parse_filter("Items/any(d:d/Quantity gt 100)"sv));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 1u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 1);
                };
            };

            when("The lambda variable hides a property of the same name") = []
            {
                then("m/instrument is the member, and an unprefixed name is the owner") = []
                {
                    const auto hidden = json::parse(
                        R"({"_id":1,"m":"nope","rows":[{"instrument":"FI0009000681"}]})"s);
                    const auto owned = json::parse(
                        R"({"_id":2,"status":"open","options":[{"status":"closed"}]})"s);
                    const auto docs = object{object::array{hidden, owned}};

                    const auto by_member = filter_documents_by_parsed(
                        docs, parse_filter("rows/any(m: m/instrument eq 'FI0009000681')"sv));
                    require_eq(by_member.get<object::array>().size(), 1u);

                    const auto by_owner = filter_documents_by_parsed(
                        docs, parse_filter("options/any(o: status eq 'open')"sv));
                    require_eq(by_owner.get<object::array>().size(), 1u);
                    check_eq(static_cast<integer_type>(by_owner.get<object::array>()[0]["_id"s]), 2);

                    const auto by_member_status = filter_documents_by_parsed(
                        docs, parse_filter("options/any(o: o/status eq 'closed')"sv));
                    require_eq(by_member_status.get<object::array>().size(), 1u);

                    const auto not_owner = filter_documents_by_parsed(
                        docs, parse_filter("options/any(o: status eq 'closed')"sv));
                    check_eq(not_owner.get<object::array>().size(), 0u);
                };
            };
        };

        given("any is applied before $top on a stored collection") = []
        {
            const auto test_file = "./odata_any_top_test.db"s;

            when("The match is not in the first unfiltered page") = [test_file]
            {
                then("$top keeps the match") = [test_file]
                {
                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                    auto engine = yar::db::engine{test_file};
                    auto miss = json::parse(R"({"options":[]})"s);
                    auto hit = json::parse(
                        R"({"options":[{"securitiesMovements":[{"instrument":"OTHER"}]},{"securitiesMovements":[{"instrument":"FI0009000681"}]}]})"s);
                    require_true(engine.create("events"s, miss).has_value());
                    require_true(engine.create("events"s, hit).has_value());

                    auto selector = object{{"$top"s, 1ll}};
                    const auto docs = read_with_parsed_filter(
                        engine,
                        "events"s,
                        selector,
                        parse_filter("options/any(o: o/securitiesMovements/any(m: m/instrument eq 'FI0009000681'))"sv));
                    const auto& rows = docs.get<object::array>();
                    require_eq(rows.size(), 1u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 2);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };
        };

        given("A malformed any") = []
        {
            when("The lambda is nested nine deep or the colon is missing") = []
            {
                then("Parsing is rejected") = []
                {
                    auto ninth = "v eq 1"s;
                    for(auto level = 0; level < 9; ++level)
                        ninth = "f/any(v: " + ninth + ")";
                    require_throws_as<std::invalid_argument>([&]
                    {
                        std::ignore = parse_filter(ninth);
                    });
                    require_throws_as<std::invalid_argument>([]
                    {
                        std::ignore = parse_filter("options/any(o o/instrument eq 'x')"sv);
                    });
                    require_throws_as<std::invalid_argument>([]
                    {
                        std::ignore = parse_filter("any(d:d/Quantity gt 100)"sv);
                    });
                };
            };
        };
    };

    scenario("all matches every element inside an array, [yardb]") = []
    {
        const auto line_filter = "lines/all(l: l/qty gt 0)"sv;

        const auto every = json::parse(R"({"_id":1,"lines":[{"qty":1},{"qty":2}]})"s);
        const auto one_zero = json::parse(R"({"_id":2,"lines":[{"qty":5},{"qty":0}]})"s);
        const auto empty_lines = json::parse(R"({"_id":3,"lines":[]})"s);
        const auto missing_lines = json::parse(R"({"_id":4,"note":"none"})"s);
        const auto lines_object = json::parse(R"({"_id":5,"lines":{"qty":3}})"s);

        given("Orders with a lines array") = [=]
        {
            when("Every qty is positive, one is zero, the array is empty, missing, or not an array") = [=]
            {
                then("all keeps the full match and the empty array") = [=]
                {
                    const auto docs = object{object::array{
                        every, one_zero, empty_lines, missing_lines, lines_object}};
                    const auto matched = filter_documents_by_parsed(docs, parse_filter(line_filter));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 2u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 1);
                    check_eq(static_cast<integer_type>(rows[1]["_id"s]), 3);
                };
            };

            when("The call is written without a space after the colon") = [=]
            {
                then("lines/all(l:l/qty gt 0) matches the same rows") = [=]
                {
                    const auto docs = object{object::array{every, one_zero, empty_lines}};
                    const auto matched = filter_documents_by_parsed(
                        docs, parse_filter("lines/all(l:l/qty gt 0)"sv));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 2u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 1);
                    check_eq(static_cast<integer_type>(rows[1]["_id"s]), 3);
                };
            };

            when("all is negated, combined, or nested") = [=]
            {
                then("not all keeps a partial miss and a missing array, not an empty one") = [=]
                {
                    const auto docs = object{object::array{
                        every, one_zero, empty_lines, missing_lines, lines_object}};
                    const auto matched = filter_documents_by_parsed(
                        docs, parse_filter(("not "s + std::string{line_filter})));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 3u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 2);
                    check_eq(static_cast<integer_type>(rows[1]["_id"s]), 4);
                    check_eq(static_cast<integer_type>(rows[2]["_id"s]), 5);
                };

                then("or status eq keeps either side") = [=]
                {
                    auto kept = json::parse(R"({"_id":6,"status":"open","lines":[{"qty":0}]})"s);
                    const auto docs = object{object::array{one_zero, kept, every}};
                    const auto matched = filter_documents_by_parsed(
                        docs,
                        parse_filter(("status eq 'open' or "s + std::string{line_filter})));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 2u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 6);
                    check_eq(static_cast<integer_type>(rows[1]["_id"s]), 1);
                };

                then("and status eq keeps only the open full match") = [=]
                {
                    auto open_miss = json::parse(R"({"_id":7,"status":"open","lines":[{"qty":0}]})"s);
                    auto open_hit = json::parse(R"({"_id":8,"status":"open","lines":[{"qty":4}]})"s);
                    const auto docs = object{object::array{every, open_miss, open_hit}};
                    const auto matched = filter_documents_by_parsed(
                        docs,
                        parse_filter(("status eq 'open' and "s + std::string{line_filter})));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 1u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 8);
                };

                then("a nested all requires every movement of every option") = [=]
                {
                    const auto hit = json::parse(
                        R"({"_id":1,"options":[{"securitiesMovements":[{"qty":1},{"qty":2}]},{"securitiesMovements":[{"qty":3}]}]})");
                    const auto miss = json::parse(
                        R"({"_id":2,"options":[{"securitiesMovements":[{"qty":1},{"qty":0}]}]})");
                    const auto empty_options = json::parse(R"({"_id":3,"options":[]})"s);
                    const auto empty_inner = json::parse(
                        R"({"_id":4,"options":[{"securitiesMovements":[]}]})"s);
                    const auto docs = object{object::array{hit, miss, empty_options, empty_inner}};
                    const auto matched = filter_documents_by_parsed(
                        docs,
                        parse_filter(
                            "options/all(o: o/securitiesMovements/all(m: m/qty gt 0))"sv));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 3u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 1);
                    check_eq(static_cast<integer_type>(rows[1]["_id"s]), 3);
                    check_eq(static_cast<integer_type>(rows[2]["_id"s]), 4);
                };

                then("any of an all keeps an option whose lines all match") = [=]
                {
                    const auto hit = json::parse(
                        R"({"_id":1,"options":[{"lines":[{"qty":0}]},{"lines":[{"qty":2},{"qty":3}]}]})");
                    const auto miss = json::parse(
                        R"({"_id":2,"options":[{"lines":[{"qty":2},{"qty":0}]}]})");
                    const auto docs = object{object::array{hit, miss}};
                    const auto matched = filter_documents_by_parsed(
                        docs,
                        parse_filter("options/any(o: o/lines/all(l: l/qty gt 0))"sv));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 1u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 1);
                };
            };
        };

        given("all() and a primitive array") = []
        {
            when("The member itself is compared") = []
            {
                then("tags/all(t: t eq 'red') needs every string") = []
                {
                    const auto docs = object{object::array{
                        json::parse(R"({"_id":1,"tags":["red","red"]})"s),
                        json::parse(R"({"_id":2,"tags":["red","blue"]})"s),
                        json::parse(R"({"_id":3,"tags":[]})"s),
                        json::parse(R"({"_id":4})"s),
                        json::parse(R"({"_id":5,"tags":"red"})"s)
                    }};
                    const auto matched = filter_documents_by_parsed(
                        docs, parse_filter("tags/all(t: t eq 'red')"sv));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 2u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 1);
                    check_eq(static_cast<integer_type>(rows[1]["_id"s]), 3);
                };

                then("a predicate and still requires both comparisons") = []
                {
                    const auto docs = object{object::array{
                        json::parse(R"({"_id":1,"lines":[{"qty":1},{"qty":9}]})"s),
                        json::parse(R"({"_id":2,"lines":[{"qty":1},{"qty":10}]})"s)
                    }};
                    const auto matched = filter_documents_by_parsed(
                        docs, parse_filter("lines/all(l: l/qty gt 0 and l/qty lt 10)"sv));
                    const auto& rows = matched.get<object::array>();
                    require_eq(rows.size(), 1u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 1);
                };
            };

            when("The lambda variable hides a property of the same name") = []
            {
                then("l/qty is the member") = []
                {
                    const auto hidden = json::parse(
                        R"({"_id":1,"l":{"qty":0},"lines":[{"qty":4}]})"s);
                    const auto docs = object{object::array{hidden}};
                    const auto matched = filter_documents_by_parsed(
                        docs, parse_filter("lines/all(l: l/qty gt 0)"sv));
                    require_eq(matched.get<object::array>().size(), 1u);
                };
            };
        };

        given("all is applied before $top on a stored collection") = []
        {
            const auto test_file = "./odata_all_top_test.db"s;

            when("The match is not in the first unfiltered page") = [test_file]
            {
                then("$top keeps the match") = [test_file]
                {
                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                    auto engine = yar::db::engine{test_file};
                    auto miss = json::parse(R"({"lines":[{"qty":0}]})"s);
                    auto hit = json::parse(R"({"lines":[{"qty":2},{"qty":3}]})"s);
                    require_true(engine.create("orders"s, miss).has_value());
                    require_true(engine.create("orders"s, hit).has_value());

                    auto selector = object{{"$top"s, 1ll}};
                    const auto docs = read_with_parsed_filter(
                        engine,
                        "orders"s,
                        selector,
                        parse_filter("lines/all(l: l/qty gt 0)"sv));
                    const auto& rows = docs.get<object::array>();
                    require_eq(rows.size(), 1u);
                    check_eq(static_cast<integer_type>(rows[0]["_id"s]), 2);

                    std::remove(test_file.c_str());
                    std::remove((test_file + ".pid").c_str());
                };
            };
        };

        given("A malformed all") = []
        {
            when("The lambda is nested nine deep, the colon is missing, or the call is bare") = []
            {
                then("Parsing is rejected") = []
                {
                    auto ninth = "v eq 1"s;
                    for(auto level = 0; level < 9; ++level)
                        ninth = "f/all(v: " + ninth + ")";
                    require_throws_as<std::invalid_argument>([&]
                    {
                        std::ignore = parse_filter(ninth);
                    });
                    require_throws_as<std::invalid_argument>([]
                    {
                        std::ignore = parse_filter("lines/all(l l/qty gt 0)"sv);
                    });
                    require_throws_as<std::invalid_argument>([]
                    {
                        std::ignore = parse_filter("lines/all()"sv);
                    });
                    require_throws_as<std::invalid_argument>([]
                    {
                        std::ignore = parse_filter("all(l: l/qty gt 0)"sv);
                    });

                    auto message = ""s;
                    try
                    {
                        std::ignore = parse_filter("lines/all()"sv);
                    }
                    catch(const std::invalid_argument& error)
                    {
                        message = error.what();
                    }
                    require_true(message.starts_with("all "sv));
                };
            };
        };
    };

    scenario("tolower and toupper fold ASCII case, [yardb]") = []
    {
        given("Names whose case changes in the middle") = []
        {
            const auto docs = object{object::array{
                object{{"name"s, "NorDEA"s}},
                object{{"name"s, "NORDEA"s}},
                object{{"name"s, "nordea"s}},
                object{{"name"s, "acme"s}},
                object{{"name"s, "Acme"s}},
                object{{"name"s, "Nor-DEA"s}, {"party"s, object{{"name"s, "NorDEA"s}}}},
                object{{"name"s, 1}}
            }};

            when("contains folds the field and the literal") = [docs]
            {
                then("NorDEA matches nordea and a bare contains stays case-sensitive") = [docs]
                {
                    const auto folded = filter_documents_by_parsed(
                        docs, parse_filter("contains(tolower(name), 'nordea')"sv));
                    require_eq(folded.get<object::array>().size(), 3u);

                    const auto both = filter_documents_by_parsed(
                        docs, parse_filter("contains(tolower(name), tolower('NorDEA'))"sv));
                    require_eq(both.get<object::array>().size(), 3u);

                    const auto upper = filter_documents_by_parsed(
                        docs, parse_filter("contains(toupper(name), 'NORDEA')"sv));
                    require_eq(upper.get<object::array>().size(), 3u);

                    const auto bare = filter_documents_by_parsed(
                        docs, parse_filter("contains(name, 'Acme')"sv));
                    require_eq(bare.get<object::array>().size(), 1u);
                    require_eq(bare.get<object::array>()[0]["name"s].get<string>(), "Acme"s);

                    const auto hyphen = filter_documents_by_parsed(
                        docs, parse_filter("contains(tolower(name), 'nor-dea')"sv));
                    require_eq(hyphen.get<object::array>().size(), 1u);
                    require_eq(hyphen.get<object::array>()[0]["name"s].get<string>(), "Nor-DEA"s);
                };
            };

            when("The contains is negated or the field is missing or not a string") = [docs]
            {
                then("The negation is the complement and a non-string does not match") = [docs]
                {
                    const auto negated = filter_documents_by_parsed(
                        docs, parse_filter("not contains(tolower(name), 'nordea')"sv));
                    const auto& rows = negated.get<object::array>();
                    require_eq(rows.size(), 4u);
                    for(const auto& row : rows)
                    {
                        if(row["name"s].is_string())
                        {
                            const auto name = row["name"s].get<string>();
                            require_true(name != "NorDEA"s and name != "NORDEA"s and name != "nordea"s);
                        }
                    }

                    const auto missing = filter_documents_by_parsed(
                        docs, parse_filter("contains(tolower(absent), 'nordea')"sv));
                    require_eq(missing.get<object::array>().size(), 0u);
                    const auto missing_not = filter_documents_by_parsed(
                        docs, parse_filter("not contains(tolower(absent), 'nordea')"sv));
                    require_eq(missing_not.get<object::array>().size(), docs.get<object::array>().size());
                };
            };

            when("The path is nested or the comparison is eq") = [docs]
            {
                then("The nested name matches and eq uses the folded field") = [docs]
                {
                    const auto nested = filter_documents_by_parsed(
                        docs, parse_filter("contains(tolower(party/name), 'nordea')"sv));
                    require_eq(nested.get<object::array>().size(), 1u);
                    require_eq(nested.get<object::array>()[0]["name"s].get<string>(), "Nor-DEA"s);

                    const auto eq = filter_documents_by_parsed(
                        docs, parse_filter("tolower(name) eq 'nordea'"sv));
                    require_eq(eq.get<object::array>().size(), 3u);

                    const auto [selector, filters] = parse_and_filter("name eq tolower('ACME')"sv);
                    require_true(filters.empty());
                    require_eq(selector["name"s].get<string>(), "acme"s);
                    const auto literal = filter_documents_by_parsed(
                        docs, parse_filter("name eq tolower('ACME')"sv));
                    require_eq(literal.get<object::array>().size(), 1u);
                    require_eq(literal.get<object::array>()[0]["name"s].get<string>(), "acme"s);
                };
            };
        };

        given("An indexed name") = []
        {
            when("startswith wraps the field in tolower") = []
            {
                then("The prefix range is not used") = []
                {
                    auto folded = parse_filter("startswith(tolower(name), 'ab')"sv).and_string_filters;
                    auto selector = object{};
                    lower_startswith_filters(std::vector<std::string>{"name"s}, selector, folded);
                    require_eq(folded.size(), 1u);
                    require_eq(folded[0].field_case, ascii_case::lower);
                    require_true(selector.empty());

                    auto plain = parse_filter("startswith(name, tolower('AB'))"sv).and_string_filters;
                    require_eq(plain.size(), 1u);
                    require_eq(plain[0].value, "ab"sv);
                    require_eq(plain[0].field_case, ascii_case::identity);
                    auto lowered = object{};
                    lower_startswith_filters(std::vector<std::string>{"name"s}, lowered, plain);
                    require_true(plain.empty());
                    require_eq(lowered["name"s]["$gte"s].get<string>(), "ab"s);
                };
            };
        };

        given("A malformed tolower or toupper") = []
        {
            when("The call has no argument or wraps a non-string literal") = []
            {
                then("Parsing is rejected") = []
                {
                    const auto rejected = [](std::string_view expr, std::string_view prefix)
                    {
                        try
                        {
                            std::ignore = parse_filter(expr);
                            require_true(false);
                        }
                        catch(const std::invalid_argument& e)
                        {
                            require_true(std::string_view{e.what()}.starts_with(prefix));
                        }
                    };
                    rejected("tolower()"sv, "tolower "sv);
                    rejected("toupper()"sv, "toupper "sv);
                    rejected("contains(name, tolower(1))"sv, "tolower "sv);
                    rejected("tolower(1) eq 'a'"sv, "tolower "sv);
                };
            };
        };
    };

    scenario("indexof, substring, length, year, month, and day compare computed values, [yardb]") = []
    {
        given("Bonds, dates, and values that are not strings") = []
        {
            const auto matched_names = [](const object& docs, std::string_view expr)
            {
                auto names = std::vector<string>{};
                const auto matched = filter_documents_by_parsed(docs, parse_filter(expr));
                for(const auto& row : matched.get<object::array>())
                {
                    if(row.has("name"s) and row["name"s].is_string())
                        names.push_back(row["name"s].get<string>());
                    else
                        names.push_back(""s);
                }
                std::ranges::sort(names);
                return names;
            };

            const auto stamp = xson::to_time_point("2026-10-26T15:04:05.123Z");
            const auto docs = object{object::array{
                object{
                    {"name"s, "James Bond"s},
                    {"isin"s, "FI0009000681"s},
                    {"tradeDate"s, "2026-10-26"s},
                    {"party"s, object{{"tradeDate"s, "2026-10-26"s}}}},
                object{
                    {"name"s, "Bob"s},
                    {"isin"s, "US0378331005"s},
                    {"tradeDate"s, "2025-01-02T00:00:00.000Z"s}},
                object{
                    {"name"s, "Ada"s},
                    {"isin"s, "FI4000297767"s},
                    {"tradeDate"s, "2026-03-15T08:00:00+02:00"s}},
                object{
                    {"name"s, "O'Brien"s},
                    {"isin"s, ""s},
                    {"tradeDate"s, stamp}},
                object{
                    {"name"s, "Eve"s},
                    {"isin"s, "DE0000000001"s}},
                object{
                    {"name"s, 1},
                    {"isin"s, 12},
                    {"tradeDate"s, 2026}},
                object{{"name"s, "bond"s}, {"tradeDate"s, "2026-02-29"s}},
                object{{"name"s, ""s}, {"tradeDate"s, "2024-02-29"s}}
            }};

            when("indexof returns the first match or -1") = [docs, matched_names]
            {
                then("ge 0 keeps Bond, eq -1 keeps the others that are strings, and a missing field is not -1") = [docs, matched_names]
                {
                    require_eq(matched_names(docs, "indexof(name,'Bond') ge 0"sv), std::vector<string>{"James Bond"s});
                    require_eq(
                        matched_names(docs, "indexof(name, 'Bond') eq 6"sv),
                        std::vector<string>{"James Bond"s});
                    require_eq(
                        matched_names(docs, "indexof(name,'bond') ge 0"sv),
                        std::vector<string>{"bond"s});
                    require_eq(
                        matched_names(docs, "indexof(name,'Bond') eq -1"sv),
                        std::vector<string>{""s, "Ada"s, "Bob"s, "Eve"s, "O'Brien"s, "bond"s});
                    require_eq(matched_names(docs, "indexof(absent,'Bond') eq -1"sv), std::vector<string>{});
                    require_eq(
                        matched_names(docs, "indexof(name, 'O''Brien') eq 0"sv),
                        std::vector<string>{"O'Brien"s});
                    require_eq(matched_names(docs, "indexof(name,'') eq 0"sv).size(), 7u);

                    const auto [selector, filters] = parse_and_filter("indexof(name,'Bond') ge 0"sv);
                    require_true(selector.empty());
                    require_eq(filters.size(), 1u);
                    require_eq(filters[0].computed, "indexof"sv);
                    require_eq(filters[0].function, "ge"sv);
                    require_eq(filters[0].field, "name"sv);
                    require_eq(filters[0].argument, "Bond"sv);
                };
            };

            when("substring takes a start and an optional length") = [docs, matched_names]
            {
                then("A prefix matches, the tail matches, and past the end is empty") = [docs, matched_names]
                {
                    require_eq(
                        matched_names(docs, "substring(isin,0,2) eq 'FI'"sv),
                        std::vector<string>{"Ada"s, "James Bond"s});
                    require_eq(
                        matched_names(docs, "substring(isin, 2) eq '0009000681'"sv),
                        std::vector<string>{"James Bond"s});
                    require_eq(
                        matched_names(docs, "substring(isin,0,2) eq 'FI' and year(tradeDate) eq 2026"sv),
                        std::vector<string>{"Ada"s, "James Bond"s});
                    require_eq(matched_names(docs, "substring(isin,20,2) eq ''"sv).size(), 5u);
                    require_eq(matched_names(docs, "substring(name,0,0) eq ''"sv).size(), 7u);
                    require_eq(matched_names(docs, "substring(name,-1,1) eq 'J'"sv), std::vector<string>{});
                    require_eq(matched_names(docs, "not substring(name,-1,1) eq 'J'"sv).size(), docs.get<object::array>().size());
                    require_eq(matched_names(docs, "substring(isin,0,2) eq 'FI'"sv).size(), 2u);
                    require_eq(matched_names(docs, "substring(absent,0,2) eq 'FI'"sv), std::vector<string>{});
                };
            };

            when("length counts the string") = [docs, matched_names]
            {
                then("gt 3 keeps the longer names and a number does not match") = [docs, matched_names]
                {
                    require_eq(
                        matched_names(docs, "length(name) gt 3"sv),
                        std::vector<string>{"James Bond"s, "O'Brien"s, "bond"s});
                    require_eq(matched_names(docs, "length(name) eq 3"sv), std::vector<string>{"Ada"s, "Bob"s, "Eve"s});
                    require_eq(matched_names(docs, "length(name) eq 3.0"sv), std::vector<string>{"Ada"s, "Bob"s, "Eve"s});
                    require_eq(matched_names(docs, "length(name) eq 0"sv), std::vector<string>{""s});
                    require_eq(matched_names(docs, "length(name) gt '3'"sv), std::vector<string>{});
                    require_eq(
                        matched_names(docs, "not length(name) gt 3"sv).size(),
                        docs.get<object::array>().size() - 3u);
                    require_eq(
                        matched_names(docs, "length(name) gt 3 or name eq 'Bob'"sv),
                        std::vector<string>{"Bob"s, "James Bond"s, "O'Brien"s, "bond"s});

                    const auto [selector, filters] = parse_and_filter("length(name) gt 3"sv);
                    require_true(selector.empty());
                    require_eq(filters[0].computed, "length"sv);
                    require_eq(filters[0].function, "gt"sv);
                    require_eq(static_cast<integer_type>(filters[0].literal), 3);
                };
            };

            when("year, month, and day read a date or a timestamp") = [docs, matched_names]
            {
                then("The calendar date matches and a bad date or a number does not") = [docs, matched_names]
                {
                    require_eq(
                        matched_names(docs, "year(tradeDate) eq 2026"sv),
                        std::vector<string>{"Ada"s, "James Bond"s, "O'Brien"s});
                    require_eq(matched_names(docs, "month(tradeDate) eq 10"sv), std::vector<string>{"James Bond"s, "O'Brien"s});
                    require_eq(matched_names(docs, "day(tradeDate) eq 26"sv), std::vector<string>{"James Bond"s, "O'Brien"s});
                    require_eq(matched_names(docs, "month(tradeDate) eq 3"sv), std::vector<string>{"Ada"s});
                    require_eq(matched_names(docs, "day(tradeDate) eq 15"sv), std::vector<string>{"Ada"s});
                    require_eq(matched_names(docs, "year(tradeDate) eq 2024"sv), std::vector<string>{""s});
                    require_eq(matched_names(docs, "year(tradeDate) eq 2025"sv), std::vector<string>{"Bob"s});
                    require_eq(matched_names(docs, "year(party/tradeDate) eq 2026"sv), std::vector<string>{"James Bond"s});
                    require_eq(matched_names(docs, "year(absent) eq 2026"sv), std::vector<string>{});
                    require_eq(
                        matched_names(docs, "not year(tradeDate) eq 2026"sv).size(),
                        docs.get<object::array>().size() - 3u);
                    require_eq(matched_names(docs, "year(tradeDate) eq 2026.0"sv).size(), 3u);
                };
            };
        };

        given("A repeated group") = []
        {
            when("length is used inside any") = []
            {
                then("A member with a long name matches") = []
                {
                    const auto docs = object{object::array{
                        object{{"name"s, "hit"s}, {"items"s, object::array{
                            object{{"name"s, "Bo"s}},
                            object{{"name"s, "Bond"s}}}}},
                        object{{"name"s, "miss"s}, {"items"s, object::array{
                            object{{"name"s, "Bo"s}}}}}
                    }};
                    const auto matched = filter_documents_by_parsed(
                        docs, parse_filter("items/any(d: length(d/name) gt 3)"sv));
                    require_eq(matched.get<object::array>().size(), 1u);
                    require_eq(matched.get<object::array>()[0]["name"s].get<string>(), "hit"s);
                };
            };
        };

        given("A malformed value function") = []
        {
            when("The arity, the argument, or the comparison is wrong") = []
            {
                then("Parsing is rejected and the message names the function") = []
                {
                    const auto rejected = [](std::string_view expr, std::string_view prefix)
                    {
                        try
                        {
                            std::ignore = parse_filter(expr);
                            require_true(false);
                        }
                        catch(const std::invalid_argument& error)
                        {
                            require_true(std::string_view{error.what()}.starts_with(prefix));
                        }
                    };
                    rejected("indexof(name)"sv, "indexof "sv);
                    rejected("indexof(name,'a','b') ge 0"sv, "indexof "sv);
                    rejected("indexof(name, Bond) ge 0"sv, "indexof "sv);
                    rejected("indexof('name','a') ge 0"sv, "indexof "sv);
                    rejected("indexof(name"sv, "indexof "sv);
                    rejected("substring(isin)"sv, "substring "sv);
                    rejected("substring(isin,0,2,3) eq 'FI'"sv, "substring "sv);
                    rejected("substring(isin,'0',2) eq 'FI'"sv, "substring "sv);
                    rejected("substring(isin,0.5,2) eq 'FI'"sv, "substring "sv);
                    rejected("length()"sv, "length "sv);
                    rejected("length(name,1) gt 3"sv, "length "sv);
                    rejected("length(name)"sv, "length "sv);
                    rejected("length('abc') gt 1"sv, "length "sv);
                    rejected("length(name) gt3"sv, "length "sv);
                    rejected("year()"sv, "year "sv);
                    rejected("year(tradeDate,1) eq 2026"sv, "year "sv);
                    rejected("year(1) eq 2026"sv, "year "sv);
                    rejected("month()"sv, "month "sv);
                    rejected("month(tradeDate, 1) eq 1"sv, "month "sv);
                    rejected("day()"sv, "day "sv);
                    rejected("day(tradeDate, 1) eq 1"sv, "day "sv);
                };
            };
        };
    };

    scenario("$search matches string values the way contains does, [yardb]") = []
    {
        given("Instruments with nested strings, keys, and non-strings") = []
        {
            auto docs = object{object::array{
                object{
                    {"_id"s, 1ll},
                    {"name"s, "Euro Bond"s},
                    {"kind"s, "FixedIncome"s},
                    {"currency"s, "EUR"s},
                    {"qty"s, 42ll},
                    {"tags"s, {"gov"s, "EUR"s}},
                    {"issuer"s, object{{"title"s, "Bond House"s}}},
                    {"lines"s, object{object::array{
                        object{{"isin"s, "FI0009000681"s}}
                    }}}
                },
                object{
                    {"_id"s, 2ll},
                    {"name"s, "bond fund"s},
                    {"kind"s, "Equity"s},
                    {"currency"s, "USD"s}
                },
                object{
                    {"_id"s, 3ll},
                    {"name"s, "Cash"s},
                    {"Bond"s, "ticker"s},
                    {"qty"s, 42ll},
                    {"active"s, true}
                },
                object{
                    {"_id"s, 4ll},
                    {"name"s, "Bill"s},
                    {"code"s, 100ll},
                    {"@odata.etag"s, "Bond"s}
                }
            }};

            when("The phrase is Bond") = [docs]
            {
                then("Keeps a document when any string value contains it") = [docs]
                {
                    const auto phrase = parse_search("Bond"sv);
                    require_eq(phrase, "Bond"s);

                    const auto result = filter_documents_by_search(docs, phrase);
                    const auto& items = result.get<object::array>();
                    require_eq(items.size(), 1u);
                    require_eq(items[0]["name"s].get<string>(), "Euro Bond"s);
                    require_true(document_matches_search(items[0], "FI0009000681"sv));
                    require_true(document_matches_search(items[0], "EUR"sv));
                    require_true(document_matches_search(items[0], "Bond House"sv));
                };
            };

            when("The phrase differs by case, or only a key or non-string would match") = [docs]
            {
                then("Those documents stay out, the same way contains would") = [docs]
                {
                    const auto& items = docs.get<object::array>();
                    require_false(document_matches_search(items[0], "bond"sv));
                    require_true(document_matches_search(items[1], "bond"sv));
                    require_false(document_matches_search(items[1], "Bond"sv));
                    require_false(document_matches_search(items[2], "Bond"sv));
                    require_true(document_matches_search(items[2], "ticker"sv));
                    require_true(document_matches_search(items[2], "Cash"sv));
                    require_false(document_matches_search(items[2], "42"sv));
                    require_false(document_matches_search(items[2], "true"sv));
                    require_false(document_matches_search(items[3], "100"sv));
                    require_false(document_matches_search(items[3], "Bond"sv));
                    require_false(document_matches_search(items[3], "{"sv));
                    require_false(document_matches_search(items[2], "active"sv));
                };
            };

            when("Search is combined with a filter") = [docs]
            {
                then("A document must match both") = [docs]
                {
                    const auto euros = filter_by_parsed(docs, parse_filter("currency eq 'EUR'"sv));
                    const auto both = filter_documents_by_search(euros, parse_search("Bond"sv));
                    require_eq(both.get<object::array>().size(), 1u);
                    require_eq(both.get<object::array>()[0]["name"s].get<string>(), "Euro Bond"s);

                    const auto dollars = filter_by_parsed(docs, parse_filter("currency eq 'USD'"sv));
                    const auto none = filter_documents_by_search(dollars, "Bond"sv);
                    require_eq(none.get<object::array>().size(), 0u);
                };
            };

            when("The phrase is empty") = []
            {
                then("Parsing is rejected") = []
                {
                    require_throws_as<std::invalid_argument>([]
                    {
                        std::ignore = parse_search(""sv);
                    });
                };
            };
        };
    };

    return true;
}

const auto _ = register_odata_tests();

} // namespace yar::odata_unit_test

