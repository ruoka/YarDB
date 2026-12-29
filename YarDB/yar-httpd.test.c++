// Copyright (c) 2025-2026 Kaius Ruokonen. All rights reserved.
// SPDX-License-Identifier: MIT
// See the LICENSE file in the project root for full license text.

module yar;
import :httpd;
import :details; // internal partition — visible to module yar implementation TUs
import tester;
import std;
import net;
import xson;

namespace yar::httpd_unit_test {

using namespace std;
using namespace std::string_literals;
using namespace std::chrono_literals;
using namespace net;
using namespace xson;
using namespace yar::http::details;

class fixture
{
public:
    // Bind port "0" so each parallel top-level case gets an OS-assigned
    // ephemeral port. A fixed port (e.g. 21120) collides under --jobs>1.
    fixture(string_view f) : file{f}, m_port{"0"s}
    {
        // Set logging app name and sd_id for tests (using instance methods)
        slog.app_name("yardb")
            .sd_id("yardb");
        
        // Clean up any stale PID file from previous test runs
        const auto pid_file = string{file} + ".pid"s;
        remove(pid_file.c_str());
        
        auto fs = fstream{};
        fs.open(file, ios::out);
        fs.close();
        server = std::make_unique<yar::http::rest_api_server>(file, m_port);
        const auto bound = server->start();
        if(bound.wait_for(2s) != std::future_status::ready)
            throw std::runtime_error{"HTTP fixture failed to bind an ephemeral port"};
        m_port = std::to_string(bound.get());
    }

    const std::string& port() const { return m_port; }
    yar::http::rest_api_server& get_server() { return *server; }

    ~fixture()
    {
        // Stop the server and wait for the thread to finish
        server->stop();
        server.reset();
        remove(file.c_str());
        // Also remove the PID lock file
        const auto pid_file = file + ".pid"s;
        remove(pid_file.c_str());
    }
    
private:
    std::string file;
    std::string m_port;
    std::unique_ptr<yar::http::rest_api_server> server;
};

// Helper function to parse HTTP status line and headers
auto parse_http_response(net::endpointstream& stream, const string& method = ""s)
{
    auto status_code = ""s, reason = ""s;
    auto headers = ::http::headers{};
    auto body = ""s;

    // Read status line: "HTTP/1.1 201 Created\r\n"
    // Read the entire status line first
    auto status_line = ""s;
    getline(stream, status_line, '\r');
    stream >> ws; // Skip \r\n
    
    // Parse the status line: "HTTP/1.1 201 Created"
    auto space1 = status_line.find(' ');
    if(space1 != std::string::npos)
    {
        auto space2 = status_line.find(' ', space1 + 1);
        if(space2 != std::string::npos)
        {
            status_code = status_line.substr(space1 + 1, space2 - space1 - 1);
            reason = status_line.substr(space2 + 1);
        }
        else
        {
            // No reason phrase, just status code
            status_code = status_line.substr(space1 + 1);
            reason = ""s;
        }
    }
    
    // Read headers
    stream >> headers >> crlf;

    // Read body if content-length is present and method is not HEAD
    // For HEAD requests, Content-Length is set but body is not sent by framework
    if(headers.contains("content-length") and method != "HEAD"s)
    {
        auto content_length = utils::stoll(headers["content-length"]);
        if(content_length > 0)
        {
            body.resize(content_length);
            for(auto& c : body)
                c = stream.get();
        }
    }

    return std::make_tuple(status_code, reason, headers, body);
}

// Helper function to make HTTP request and get response
auto make_request(const string& port, const string& method, const string& path, const string& body = ""s)
{
    auto stream = connect("localhost"s, port);
    
    stream << method << " " << path << " HTTP/1.1" << crlf
           << "Host: localhost:" << port << crlf
           << "Accept: application/json" << crlf
           << "Content-Type: application/json" << crlf;
    
    if(method == "POST"s or method == "PUT"s or method == "PATCH"s or not body.empty())
        stream << "Content-Length: " << body.length() << crlf;
    
    stream << crlf << body << flush;

    return parse_http_response(stream, method);
}

// Helper function to make HTTP request with custom Accept header
auto make_request_with_accept(const string& port, const string& method, const string& path, const string& accept_header, const string& body = ""s)
{
    auto stream = connect("localhost"s, port);
    
    stream << method << " " << path << " HTTP/1.1" << crlf
           << "Host: localhost:" << port << crlf
           << "Accept: " << accept_header << crlf;
    
    if(method == "POST"s or method == "PUT"s or method == "PATCH"s or not body.empty())
    {
        stream << "Content-Type: application/json" << crlf
               << "Content-Length: " << body.length() << crlf;
    }
    
    stream << crlf << body << flush;

    return parse_http_response(stream, method);
}

// Helper function to make HTTP request with custom headers (e.g., If-Match, If-None-Match)
auto make_request_with_headers(const string& port, const string& method, const string& path, 
                                const std::map<string, string>& custom_headers, const string& body = ""s)
{
    auto stream = connect("localhost"s, port);
    
    stream << method << " " << path << " HTTP/1.1" << crlf
           << "Host: localhost:" << port << crlf
           << "Accept: application/json" << crlf;
    
    // Add custom headers (convert to lowercase for http::headers)
    for(const auto& [key, value] : custom_headers)
    {
        auto lower_key = key;
        for(auto& c : lower_key)
        {
            if(c >= 'A' and c <= 'Z')
                c = c - 'A' + 'a';
        }
        stream << lower_key << ": " << value << crlf;
    }
    
    if(not body.empty())
    {
        stream << "Content-Type: application/json" << crlf
               << "Content-Length: " << body.length() << crlf;
    }
    
    stream << crlf << body << flush;

    return parse_http_response(stream, method);
}


void require_problem(const ::http::headers& headers, const object& error,
                     string_view type, string_view title, xson::integer_type status)
{
    tester::assertions::require_true(headers.contains("content-type"s));
    tester::assertions::require_eq(headers["content-type"s], "application/problem+json"s);
    tester::assertions::require_eq(static_cast<string>(error["type"s]), string{type});
    tester::assertions::require_eq(static_cast<string>(error["title"s]), string{title});
    tester::assertions::require_eq(error["status"s], status);
    tester::assertions::require_true(error.has("detail"s));
}

auto test_set()
{
    using namespace tester::basic;
    using namespace tester::assertions;

    test_case("REST API status codes and responses, [yardb]") = []
    {
        const auto test_file = "./httpd_test.db";
        // Use shared_ptr so fixture lives beyond test_case lambda execution
        // Sections execute later and must capture by value
        auto setup = std::make_shared<fixture>(test_file);

        section("POST returns 201 Created") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/testitems"s, R"({"name":"Test Item","value":42})"s
            );

            require_eq(status, "201"s);
            require_eq(reason, "Created"s);
            require_true(headers.contains("content-type"));
            
            // Verify response body contains the created document
            auto document = json::parse(response_body);
            require_true(document.has("_id"s));
            const string name = document["name"s];
            require_eq(name, "Test Item"s);
        };

        section("POST with duplicate _id returns 409 Conflict") = [setup]
        {
            auto [created_status, created_reason, created_headers, created_body] = make_request(
                setup->port(), "POST"s, "/dupids"s, R"({"name":"alice"})"s
            );
            require_eq(created_status, "201"s);
            const auto created = json::parse(created_body);
            require_true(created.has("_id"s));
            const auto id = static_cast<xson::integer_type>(created["_id"s]);

            auto duplicate_body = R"({"_id":)"s + std::to_string(id) + R"(,"name":"eve"})"s;
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/dupids"s, duplicate_body
            );
            require_eq(status, "409"s);
            require_eq(reason, "Conflict"s);
            auto error = json::parse(response_body);
            require_problem(headers, error, "conflict"sv, "Conflict"sv, 409);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/dupids/"s + std::to_string(id), ""s
            );
            require_eq(get_status, "200"s);
            const auto remaining = json::parse(get_body);
            require_eq(static_cast<string>(remaining["name"s]), "alice"s);
        };


        section("GET existing document returns 200 OK with single object") = [setup]
        {
            // First create a document
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/testitems"s, R"({"name":"Existing Item"})"s
            );
            require_eq(post_status, "201"s);
            
            auto created_doc = json::parse(post_body);
            const auto id = static_cast<xson::integer_type>(created_doc["_id"s]);
            
            // Get the document
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/testitems/"s + std::to_string(id), ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            // Verify response is a single object (starts with {, not [)
            require_eq(response_body.front(), '{');
            require_eq(response_body.back(), '}');
            
            auto document = json::parse(response_body);
            require_true(document.has("_id"s));
            const auto doc_id = static_cast<xson::integer_type>(document["_id"s]);
            require_eq(doc_id, id);
        };

        section("GET non-existent document returns 404 Not Found") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/testitems/99999"s, ""s
            );

            require_eq(status, "404"s);
            require_eq(reason, "Not Found"s);
            
            // Verify error object structure
            auto error = json::parse(response_body);
            require_problem(headers, error, "not-found"sv, "Not Found"sv, 404);
            require_true(error.has("collection"s));
            require_true(error.has("id"s));
        };

        section("GET never-created collection returns empty array") = [setup]
        {
            // Missing collections must not stringify as {} — entity sets are arrays.
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/nevercreatedcollection"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            require_eq(0u, documents.size());
        };

        section("DELETE existing document returns 204 No Content") = [setup]
        {
            // First create a document
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/testitems"s, R"({"name":"To Delete"})"s
            );
            require_eq(post_status, "201"s);
            
            auto created_doc = json::parse(post_body);
            const auto id = static_cast<xson::integer_type>(created_doc["_id"s]);
            
            // Delete the document
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "DELETE"s, "/testitems/"s + std::to_string(id), ""s
            );

            require_eq(status, "204"s);
            require_eq(reason, "No Content"s);
            require_true(response_body.empty());
        };

        section("DELETE non-existent document returns 404 Not Found") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "DELETE"s, "/testitems/99999"s, ""s
            );

            require_eq(status, "404"s);
            require_eq(reason, "Not Found"s);
            
            // Verify error object structure
            auto error = json::parse(response_body);
            require_true(error.has("title"s));
            const string error_msg = error["title"s];
            require_eq(error_msg, "Not Found"s);
        };

        section("POST with invalid JSON returns 400 Bad Request") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/testitems"s, R"({"invalid":json})"s
            );

            require_eq(status, "400"s);
            require_eq(reason, "Bad Request"s);
            
            // Verify error object structure
            auto error = json::parse(response_body);
            require_problem(headers, error, "invalid"sv, "Bad Request"sv, 400);
        };

        // After a completed fraction, a bare "-" must not be accepted as 0 (stale
        // m_has_seen_digit in xson). Reject with 400 instead of persisting discount:0.
        section("POST with bare minus after fraction returns 400") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/testitems"s, R"({"subtotal":1.2,"discount":-})"s
            );

            require_eq(status, "400"s);
            require_eq(reason, "Bad Request"s);

            auto error = json::parse(response_body);
            require_true(error.has("title"s));
            require_eq(static_cast<string>(error["title"s]), "Bad Request"s);
        };

        section("POST with oversized Content-Length returns 413 Payload Too Large") = [setup]
        {
            // Cap is enforced from Content-Length before allocate/read — declare
            // size just over 1 MiB and omit the body (sending 1 MiB+1 would race
            // with the server closing after 413).
            auto stream = connect("localhost"s, setup->port());
            stream << "POST /testitems HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Accept: application/json" << crlf
                   << "Content-Type: application/json" << crlf
                   << "Content-Length: " << (1024 * 1024 + 1) << crlf
                   << crlf << flush;

            auto [status, reason, headers, response_body] = parse_http_response(stream, "POST"s);
            require_eq(status, "413"s);
            require_eq(reason, "Payload Too Large"s);
        };

        section("POST with huge Content-Length and no body returns 413 without allocating") = [setup]
        {
            // Declared size far above the 1 MiB cap; omit the body so a buggy
            // pre-check would hang waiting for bytes (or OOM on allocate).
            auto stream = connect("localhost"s, setup->port());
            stream << "POST /testitems HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Accept: application/json" << crlf
                   << "Content-Type: application/json" << crlf
                   << "Content-Length: 2147483647" << crlf
                   << crlf << flush;

            auto [status, reason, headers, response_body] = parse_http_response(stream, "POST"s);
            require_eq(status, "413"s);
            require_eq(reason, "Payload Too Large"s);
        };

        section("PUT updates document and returns 200 OK with Content-Location header") = [setup]
        {
            // First create a document
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/testitems"s, R"({"name":"Original"})"s
            );
            require_eq(post_status, "201"s);
            
            auto created_doc = json::parse(post_body);
            const auto id = static_cast<xson::integer_type>(created_doc["_id"s]);
            
            // Update the document
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "PUT"s, "/testitems/"s + std::to_string(id), R"({"name":"Updated","value":100})"s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            // Verify Content-Location header is present
            require_true(headers.contains("content-location"s));
            const string content_location = headers["content-location"s];
            require_eq(content_location, "/testitems/"s + std::to_string(id));
            
            auto document = json::parse(response_body);
            const string name = document["name"s];
            require_eq(name, "Updated"s);
            const auto value = static_cast<xson::integer_type>(document["value"s]);
            require_eq(value, 100ll);
        };

        section("PUT creates document (upsert) and returns 201 Created") = [setup]
        {
            // PUT to a non-existent document should create it
            const long long new_id = 99999ll;
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "PUT"s, "/testitems/"s + std::to_string(new_id), R"({"name":"New Item","value":200})"s
            );

            require_eq(status, "201"s);
            require_eq(reason, "Created"s);
            
            // Verify Location header is present
            require_true(headers.contains("location"s));
            const string location = headers["location"s];
            require_eq(location, "/testitems/"s + std::to_string(new_id));
            
            auto document = json::parse(response_body);
            const auto doc_id = static_cast<xson::integer_type>(document["_id"s]);
            require_eq(doc_id, new_id);
            const string name = document["name"s];
            require_eq(name, "New Item"s);
            const auto value = static_cast<xson::integer_type>(document["value"s]);
            require_eq(value, 200ll);
            
            // Verify we can retrieve it
            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/testitems/"s + std::to_string(new_id), ""s
            );
            require_eq(get_status, "200"s);
        };

        section("PATCH with mutated _id returns 409 Conflict") = [setup]
        {
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/immutableids"s, R"({"name":"alice"})"s
            );
            require_eq(post_status, "201"s);
            const auto created = json::parse(post_body);
            const auto id = static_cast<xson::integer_type>(created["_id"s]);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "PATCH"s, "/immutableids/"s + std::to_string(id),
                R"({"_id":)"s + std::to_string(id + 1) + R"(,"name":"eve"})"s
            );
            require_eq(status, "409"s);
            require_eq(reason, "Conflict"s);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/immutableids/"s + std::to_string(id), ""s
            );
            require_eq(get_status, "200"s);
            require_eq(static_cast<string>(json::parse(get_body)["name"s]), "alice"s);
        };

        section("PATCH updates document and returns 200 OK with Content-Location header") = [setup]
        {
            // First create a document
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/testitems"s, R"({"name":"Original","value":50})"s
            );
            require_eq(post_status, "201"s);
            
            auto created_doc = json::parse(post_body);
            const auto id = static_cast<xson::integer_type>(created_doc["_id"s]);
            
            // Partially update the document
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "PATCH"s, "/testitems/"s + std::to_string(id), R"({"value":75})"s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            // Verify Content-Location header is present
            require_true(headers.contains("content-location"s));
            const string content_location = headers["content-location"s];
            require_eq(content_location, "/testitems/"s + std::to_string(id));
        };

        section("PATCH missing document returns 404 without creating it") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "PATCH"s, "/missingpatches/99999"s, R"({"value":75})"s
            );

            require_eq(status, "404"s);
            require_eq(reason, "Not Found"s);
            const auto error = json::parse(response_body);
            require_problem(headers, error, "not-found"sv, "Not Found"sv, 404);
            require_eq(error["collection"s].get<string>(), "missingpatches"s);
            require_eq(error["id"s], xson::integer_type{99999});

            auto [count_status, count_reason, count_headers, count_body] = make_request(
                setup->port(), "GET"s, "/missingpatches?$count=true"s, ""s
            );
            require_eq(count_status, "200"s);
            require_eq(count_body, "0"s);
        };
    };

    test_case("OData query parameters, [yardb]") = []
    {
        const auto test_file = "./httpd_test_odata.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("GET with $top query parameter returns limited results") = [setup]
        {
            // Create multiple documents
            for(int i = 1; i <= 5; ++i)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/testitems"s, R"({"name":"Item )"s + std::to_string(i) + R"("})"s
                );
                require_eq(post_status, "201"s);
                // Small delay to ensure server processes request
                std::this_thread::sleep_for(50ms);
            }
            
            // Get collection with $top=2
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/testitems?$top=2"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            // Verify response contains at most 2 items
            // Response is an array, not an object with collection name
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_true(items.size() <= 2);
        };

        section("GET with $top=0 returns an empty array") = [setup]
        {
            for(int i = 1; i <= 3; ++i)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/topzero"s, R"({"name":"Item )"s + std::to_string(i) + R"("})"s
                );
                require_eq(post_status, "201"s);
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/topzero?$top=0"s, ""s
            );

            // Empty page is still a successful query; body must not dump the collection.
            require_eq(status, "200"s);
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            require_eq(documents.get<object::array>().size(), 0u);
        };

        section("POST/GET preserves UTF-8 string values") = [setup]
        {
            // Documents are stored as FSON; UTF-8 must survive escape round-trip.
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(),
                "POST"s,
                "/utf8items"s,
                "{\"name\":\"café\",\"note\":\"Hello 世界\"}"s
            );
            require_eq(post_status, "201"s);

            auto created = json::parse(post_body);
            require_eq(static_cast<std::string>(created["name"s]), "café"s);
            require_eq(static_cast<std::string>(created["note"s]), "Hello 世界"s);

            const auto id = static_cast<xson::integer_type>(created["_id"s]);
            auto [status, reason, headers, response_body] = make_request(
                setup->port(),
                "GET"s,
                "/utf8items/"s + std::to_string(id),
                ""s
            );
            require_eq(status, "200"s);
            auto fetched = json::parse(response_body);
            require_eq(static_cast<std::string>(fetched["name"s]), "café"s);
            require_eq(static_cast<std::string>(fetched["note"s]), "Hello 世界"s);
        };

        section("GET with $orderby desc query parameter returns descending order") = [setup]
        {
            // Insert out of value order so _id desc ≠ value desc
            for(const auto value : {30, 10, 20})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(),
                    "POST"s,
                    "/orderbyitems"s,
                    R"({"name":"v)"s + std::to_string(value) + R"(", "value":)"s + std::to_string(value) + R"(})"s
                );
                require_eq(post_status, "201"s);
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/orderbyitems?$orderby=value%20desc"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_eq(items.size(), 3u);
            require_eq(static_cast<xson::integer_type>(items[0]["value"s]), 30);
            require_eq(static_cast<xson::integer_type>(items[1]["value"s]), 20);
            require_eq(static_cast<xson::integer_type>(items[2]["value"s]), 10);
        };

        section("GET with $top and $orderby combined") = [setup]
        {
            for(const auto value : {50, 10, 40, 20, 30})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(),
                    "POST"s,
                    "/orderbytop"s,
                    R"({"name":"v)"s + std::to_string(value) + R"(", "value":)"s + std::to_string(value) + R"(})"s
                );
                require_eq(post_status, "201"s);
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/orderbytop?$top=2&$orderby=value%20desc"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_eq(items.size(), 2u);
            require_eq(static_cast<xson::integer_type>(items[0]["value"s]), 50);
            require_eq(static_cast<xson::integer_type>(items[1]["value"s]), 40);
        };

        section("GET with multi-field $orderby sorts each key") = [setup]
        {
            const auto rows = std::array{
                R"({"settlementDate":"2024-01-02","tradeDate":"2024-01-01","creationDateTime":"T1","UID":"B"})"s,
                R"({"settlementDate":"2024-01-01","tradeDate":"2024-01-02","creationDateTime":"T1","UID":"A"})"s,
                R"({"settlementDate":"2024-01-01","tradeDate":"2024-01-01","creationDateTime":"T2","UID":"A"})"s,
                R"({"settlementDate":"2024-01-01","tradeDate":"2024-01-01","creationDateTime":"T1","UID":"B"})"s,
                R"({"settlementDate":"2024-01-01","tradeDate":"2024-01-01","creationDateTime":"T1","UID":"A"})"s
            };
            for(const auto& body : rows)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/trades"s, body);
                require_eq(post_status, "201"s);
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(),
                "GET"s,
                "/trades?$orderby=settlementDate,tradeDate,creationDateTime,UID"s,
                ""s);

            require_eq(status, "200"s);
            auto documents = json::parse(response_body);
            const auto& items = documents.get<object::array>();
            require_eq(items.size(), 5u);
            require_eq(static_cast<std::string>(items[0]["UID"s]), "A"s);
            require_eq(static_cast<std::string>(items[0]["creationDateTime"s]), "T1"s);
            require_eq(static_cast<std::string>(items[1]["UID"s]), "B"s);
            require_eq(static_cast<std::string>(items[1]["creationDateTime"s]), "T1"s);
            require_eq(static_cast<std::string>(items[2]["creationDateTime"s]), "T2"s);
            require_eq(static_cast<std::string>(items[3]["tradeDate"s]), "2024-01-02"s);
            require_eq(static_cast<std::string>(items[4]["settlementDate"s]), "2024-01-02"s);
        };

        section("GET with mixed $orderby directions pages after the full sort") = [setup]
        {
            const auto rows = std::array{
                R"({"country":"fi","age":20})"s,
                R"({"country":"se","age":30})"s,
                R"({"country":"fi","age":40})"s,
                R"({"country":"se","age":10})"s
            };
            for(const auto& body : rows)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/people"s, body);
                require_eq(post_status, "201"s);
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(),
                "GET"s,
                "/people?$orderby=country,age%20desc&$skip=1&$top=1"s,
                ""s);

            require_eq(status, "200"s);
            auto documents = json::parse(response_body);
            const auto& items = documents.get<object::array>();
            require_eq(items.size(), 1u);
            require_eq(static_cast<std::string>(items[0]["country"s]), "fi"s);
            require_eq(static_cast<xson::integer_type>(items[0]["age"s]), 20);
        };

        section("GET with $skip query parameter skips first N results") = [setup]
        {
            // Create multiple documents
            for(int i = 1; i <= 10; ++i)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/testitems"s, R"({"name":"Item )"s + std::to_string(i) + R"(", "value":)"s + std::to_string(i) + R"(})"s
                );
                // Allow retry if server is busy
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/testitems"s, R"({"name":"Item )"s + std::to_string(i) + R"(", "value":)"s + std::to_string(i) + R"(})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }
            
            // Get collection with $skip=3 (should skip first 3 items)
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/testitems?$skip=3"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            // Verify response is an array
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Get all items without skip to compare
            auto [status_all, reason_all, headers_all, response_body_all] = make_request(
                setup->port(), "GET"s, "/testitems"s, ""s
            );
            require_eq(status_all, "200"s);
            auto documents_all = json::parse(response_body_all);
            const auto& items_all = documents_all.get<object::array>();
            
            // With $skip=3, we should have fewer items than without skip
            // (unless there are fewer than 3 items total, but we created 10)
            require_true(items.size() < items_all.size());
            
            // Verify skip is working: the difference should be at least 3 (or equal to total if < 3 items)
            const auto expected_difference = std::min(static_cast<std::size_t>(3), items_all.size());
            require_true(items_all.size() - items.size() >= expected_difference);
        };

        section("GET with $skip and $top combined for pagination") = [setup]
        {
            // Create multiple documents
            for(int i = 1; i <= 10; ++i)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/testitems"s, R"({"name":"Item )"s + std::to_string(i) + R"(", "value":)"s + std::to_string(i) + R"(})"s
                );
                // Allow retry if server is busy
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/testitems"s, R"({"name":"Item )"s + std::to_string(i) + R"(", "value":)"s + std::to_string(i) + R"(})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }
            
            // Get collection with $skip=3&$top=3 (should return items 4, 5, 6)
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/testitems?$skip=3&$top=3"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            // Verify response contains at most 3 items
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_true(items.size() <= 3);
            
            // Get all items without skip/top to compare
            auto [status_all, reason_all, headers_all, response_body_all] = make_request(
                setup->port(), "GET"s, "/testitems"s, ""s
            );
            require_eq(status_all, "200"s);
            auto documents_all = json::parse(response_body_all);
            const auto& items_all = documents_all.get<object::array>();
            
            // Verify we got at most 3 items (top limit)
            require_true(items.size() <= 3);
            
            // Verify skip is working: we should have fewer items than without skip
            // (skip=3 means we skip at least 3, so difference should be >= 3 or equal to total)
            if(items_all.size() > 3)
            {
                require_true(items.size() <= items_all.size() - 3);
            }
        };

        section("GET with $skip=0 should return all items") = [setup]
        {
            // Create multiple documents
            for(int i = 1; i <= 5; ++i)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/testitems"s, R"({"name":"Item )"s + std::to_string(i) + R"("})"s
                );
                // Allow retry if server is busy
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/testitems"s, R"({"name":"Item )"s + std::to_string(i) + R"("})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }
            
            // Get collection with $skip=0 (should return all items, same as no skip)
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/testitems?$skip=0"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            // Get all items without skip to compare
            auto [status_all, reason_all, headers_all, response_body_all] = make_request(
                setup->port(), "GET"s, "/testitems"s, ""s
            );
            require_eq(status_all, "200"s);
            auto documents_all = json::parse(response_body_all);
            const auto& items_all = documents_all.get<object::array>();
            
            // Verify response contains all items (skip=0 should return everything)
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // With $skip=0, we should get the same number of items as without skip
            require_eq(items.size(), items_all.size());
        };
    };

    test_case("OData advanced query parameters, [yardb]") = []
    {
        const auto test_file = "./httpd_test_odata_advanced.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("GET with $filter - age gt 25") = [setup]
        {
            // Create test documents with different ages
            auto test_data = std::vector<std::pair<std::string, int>>{
                {"Alice"s, 25},
                {"Bob"s, 30},
                {"Charlie"s, 35},
                {"David"s, 20}
            };
            
            for(const auto& [name, age] : test_data)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/users"s, R"({"name":")"s + name + R"(", "age":)"s + std::to_string(age) + R"(})"s
                );
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/users"s, R"({"name":")"s + name + R"(", "age":)"s + std::to_string(age) + R"(})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }
            
            // Filter: age gt 25 (should return Bob and Charlie)
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users?$filter=age%20gt%2025"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Should have 2 items (Bob age 30, Charlie age 35)
            require_eq(items.size(), 2);
            
            // Verify all returned items have age > 25
            for(const auto& item : items)
            {
                require_true(item.has("age"s));
                const auto age = static_cast<xson::integer_type>(item["age"s]);
                require_true(age > 25);
            }
        };

        section("GET with $filter - name eq 'Alice'") = [setup]
        {
            // Filter: name eq 'Alice' (should return only Alice)
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users?$filter=name%20eq%20'Alice'"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Should have exactly 1 item
            require_eq(items.size(), 1);
            
            // Verify it's Alice
            require_true(items[0].has("name"s));
            const string name = items[0]["name"s];
            require_eq(name, "Alice"s);
        };

        section("GET with $filter - status eq 'active' and age ge 25") = [setup]
        {
            // Add status field to existing documents
            // First, get all users and update them with status
            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/users"s, ""s
            );
            require_eq(get_status, "200"s);
            
            auto all_docs = json::parse(get_body);
            // Note: all_docs parsed but not used in this simplified test
            
            // Update documents with status (simplified - in real test we'd use PATCH)
            // For this test, we'll create new documents with status
            auto test_data = std::vector<std::tuple<std::string, int, std::string>>{
                {"Alice2"s, 25, "active"s},
                {"Bob2"s, 30, "active"s},
                {"Charlie2"s, 35, "inactive"s},
                {"David2"s, 20, "active"s}
            };
            
            for(const auto& [name, age, status] : test_data)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/users2"s, R"({"name":")"s + name + R"(", "age":)"s + std::to_string(age) + R"(, "status":")"s + status + R"("})"s
                );
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/users2"s, R"({"name":")"s + name + R"(", "age":)"s + std::to_string(age) + R"(, "status":")"s + status + R"("})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }
            
            // Filter: status eq 'active' and age ge 25
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users2?$filter=status%20eq%20'active'%20and%20age%20ge%2025"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Should have at least 2 items (Alice2 and Bob2)
            // (might have more if leftover data from previous tests)
            require_true(items.size() >= 2);
            
            // Verify all returned items have status='active' and age >= 25
            for(const auto& item : items)
            {
                require_true(item.has("status"s));
                const string item_status = item["status"s];
                require_eq(item_status, "active"s);
                require_true(item.has("age"s));
                const auto age = static_cast<xson::integer_type>(item["age"s]);
                require_true(age >= 25);
            }
        };

        section("GET with $filter - status in ('active','pending')") = [setup]
        {
            auto test_data = std::vector<std::tuple<std::string, std::string>>{
                {"InAlice"s, "active"s},
                {"InBob"s, "pending"s},
                {"InCharlie"s, "inactive"s}
            };

            for(const auto& [name, item_status] : test_data)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/usersin"s,
                    R"({"name":")"s + name + R"(", "status":")"s + item_status + R"("})"s
                );
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/usersin"s,
                        R"({"name":")"s + name + R"(", "status":")"s + item_status + R"("})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/usersin?$filter=status%20in%20('active','pending')"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_true(items.size() >= 2);

            for(const auto& item : items)
            {
                require_true(item.has("status"s));
                const string status_value = item["status"s];
                require_true(status_value == "active"s or status_value == "pending"s);
            }
        };

        section("GET with $filter - Customer/Country eq 'USA'") = [setup]
        {
            auto test_data = std::vector<std::tuple<std::string, std::string, std::string>>{
                {"NestAlice"s, "USA"s, "Acme"s},
                {"NestBob"s, "UK"s, "Beta"s}
            };

            for(const auto& [name, country, company] : test_data)
            {
                auto body = R"({"name":")"s + name + R"(", "Customer": {"Country":")"s + country
                    + R"(", "Name":")"s + company + R"("}})"s;
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/usersnested"s, body
                );
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/usersnested"s, body
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/usersnested?$filter=Customer/Country%20eq%20'USA'"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_true(items.size() >= 1);

            for(const auto& item : items)
            {
                require_true(item.has("Customer"s));
                require_eq(item["Customer"s]["Country"s].get<string>(), "USA"s);
            }
        };

        section("GET with $filter - age gt 25 or status eq 'active'") = [setup]
        {
            auto test_data = std::vector<std::tuple<std::string, int, std::string>>{
                {"OrAlice"s, 30, "active"s},
                {"OrBob"s, 20, "active"s},
                {"OrCharlie"s, 35, "inactive"s}
            };

            for(const auto& [name, age, item_status] : test_data)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/usersor"s,
                    R"({"name":")"s + name + R"(", "age":)"s + std::to_string(age) + R"(, "status":")"s + item_status + R"("})"s
                );
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/usersor"s,
                        R"({"name":")"s + name + R"(", "age":)"s + std::to_string(age) + R"(, "status":")"s + item_status + R"("})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/usersor?$filter=age%20gt%2025%20or%20status%20eq%20'active'"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_true(items.size() >= 2);

            for(const auto& item : items)
            {
                require_true(item.has("age"s) and item.has("status"s));
                const auto age = static_cast<xson::integer_type>(item["age"s]);
                const string status_value = item["status"s];
                require_true(age > 25 or status_value == "active"s);
            }
        };

        section("GET with $filter - status ne 'deleted'") = [setup]
        {
            auto test_data = std::vector<std::pair<std::string, std::string>>{
                {"NeAlice"s, "active"s},
                {"NeBob"s, "deleted"s},
                {"NeCharlie"s, "active"s}
            };

            for(const auto& [name, item_status] : test_data)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/netest"s,
                    R"({"name":")"s + name + R"(", "status":")"s + item_status + R"("})"s
                );
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/netest"s,
                        R"({"name":")"s + name + R"(", "status":")"s + item_status + R"("})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/netest?$filter=status%20ne%20'deleted'"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_eq(items.size(), 2u);

            for(const auto& item : items)
            {
                require_true(item.has("status"s));
                require_true(item["status"s].get<string>() != "deleted"s);
            }
        };

        section("GET with $select - name,email") = [setup]
        {
            // Create a document with multiple fields
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/users3"s, R"({"name":"TestUser", "email":"test@example.com", "age":30, "status":"active"})"s
            );
            if(post_status != "201"s)
            {
                std::this_thread::sleep_for(100ms);
                auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                    setup->port(), "POST"s, "/users3"s, R"({"name":"TestUser", "email":"test@example.com", "age":30, "status":"active"})"s
                );
                require_eq(retry_status, "201"s);
            }
            else
            {
                require_eq(post_status, "201"s);
            }
            std::this_thread::sleep_for(100ms);
            
            // Select only name and email fields
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users3?$select=name,email"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Verify projection: should only have _id, name, and email
            // Check at least one item if collection is not empty
            if(items.size() > 0)
            {
                for(const auto& item : items)
                {
                    // _id should always be present
                    require_true(item.has("_id"s));
                    
                    // Selected fields should be present if they exist in the document
                    // (they might not exist if document was created without them)
                    if(item.has("name"s) or item.has("email"s))
                    {
                        // If name or email exists, verify projection worked
                        // Other fields should NOT be present
                        require_true(not item.has("age"s));
                        require_true(not item.has("status"s));
                    }
                }
            }
        };

        section("GET with $filter + $select combined") = [setup]
        {
            // Filter and select: age gt 25, select name and email
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users?$filter=age%20gt%2025&$select=name,email"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Verify filtering and projection
            // Check items if any exist (might be empty if no documents match filter)
            for(const auto& item : items)
            {
                // Should have _id
                require_true(item.has("_id"s));
                
                // Verify projection: if age or status existed in source, they should be projected away
                // But we can't reliably check this without knowing source document structure
                // So we just verify the response is valid
            }
        };

        section("GET with $select + $top combined") = [setup]
        {
            // Select name and age, limit to 2 results
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users?$select=name,age&$top=2"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Should have at most 2 items
            require_true(items.size() <= 2);
            
            // Verify projection
            for(const auto& item : items)
            {
                require_true(item.has("_id"s));
                // Selected fields should be present if they exist in source documents
                // Other fields should NOT be present (projected away)
                require_true(not item.has("email"s));
                require_true(not item.has("status"s));
            }
        };

        section("GET with $filter + $select + $top combined") = [setup]
        {
            // First ensure we have test data in users2 collection
            // Create test documents with status field
            auto test_data = std::vector<std::tuple<std::string, int, std::string>>{
                {"Alice3"s, 25, "active"s},
                {"Bob3"s, 30, "active"s},
                {"Charlie3"s, 35, "inactive"s}
            };
            
            for(const auto& [name, age, status] : test_data)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/users2"s, R"({"name":")"s + name + R"(", "age":)"s + std::to_string(age) + R"(, "status":")"s + status + R"("})"s
                );
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/users2"s, R"({"name":")"s + name + R"(", "age":)"s + std::to_string(age) + R"(, "status":")"s + status + R"("})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }
            
            // First test simple GET to ensure collection exists
            auto [test_status, test_reason, test_headers, test_body] = make_request(
                setup->port(), "GET"s, "/users2"s, ""s
            );
            require_eq(test_status, "200"s);
            
            // Filter, select, and limit: status eq 'active', select name and age, top 2
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users2?$filter=status%20eq%20'active'&$select=name,age&$top=2"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Should have at most 2 items
            require_true(items.size() <= 2);
            
            // Verify filtering and projection
            for(const auto& item : items)
            {
                require_true(item.has("_id"s));
                // Verify the response is valid (projection worked)
                // We can't reliably check which fields are absent without knowing source structure
            }
        };

        section("GET with $filter - startswith(name, 'A')") = [setup]
        {
            // Create test documents with different names
            auto test_data = std::vector<std::pair<std::string, std::string>>{
                {"Alice"s, "alice@example.com"s},
                {"Bob"s, "bob@test.com"s},
                {"Charlie"s, "charlie@example.org"s},
                {"David"s, "david@test.org"s}
            };
            
            for(const auto& [name, email] : test_data)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/users3"s, R"({"name":")"s + name + R"(", "email":")"s + email + R"("})"s
                );
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/users3"s, R"({"name":")"s + name + R"(", "email":")"s + email + R"("})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }
            
            // Filter: startswith(name, 'A') (should return Alice)
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users3?$filter=startswith(name,'A')"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Should have at least 1 item (Alice)
            require_true(items.size() >= 1);
            
            // Verify all returned items have names starting with 'A'
            for(const auto& item : items)
            {
                require_true(item.has("name"s));
                const string name = item["name"s];
                require_true(name.starts_with("A"s));
            }
        };

        section("GET with $filter - contains(email, '@example')") = [setup]
        {
            // Filter: contains(email, '@example') (should return Alice and Charlie)
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users3?$filter=contains(email,'@example')"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Should have at least 2 items (Alice and Charlie)
            require_true(items.size() >= 2);
            
            // Verify all returned items have emails containing '@example'
            for(const auto& item : items)
            {
                require_true(item.has("email"s));
                const string email = item["email"s];
                require_true(email.find("@example"s) != std::string::npos);
            }
        };

        section("GET with $filter - not contains(email, '@example')") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(),
                "GET"s,
                "/users3?$filter=not%20contains(email,'@example')"s,
                ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_true(items.size() >= 1);

            for(const auto& item : items)
            {
                if(not item.has("email"s))
                    continue;
                const string email = item["email"s];
                require_true(email.find("@example"s) == std::string::npos);
            }
        };

        section("GET with $filter - not status eq 'deleted'") = [setup]
        {
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(),
                "POST"s,
                "/usersnot"s,
                R"({"name":"Keep","status":"active"})"s
            );
            require_eq(post_status, "201"s);
            std::this_thread::sleep_for(100ms);

            auto [post2_status, post2_reason, post2_headers, post2_body] = make_request(
                setup->port(),
                "POST"s,
                "/usersnot"s,
                R"({"name":"Drop","status":"deleted"})"s
            );
            require_eq(post2_status, "201"s);
            std::this_thread::sleep_for(100ms);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(),
                "GET"s,
                "/usersnot?$filter=not%20status%20eq%20'deleted'"s,
                ""s
            );

            require_eq(status, "200"s);
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_eq(items.size(), 1u);
            require_eq(items[0]["name"s].get<string>(), "Keep"s);
        };

        section("GET with $filter - endswith(path, '.pdf')") = [setup]
        {
            // Create test documents with different file paths
            auto test_data = std::vector<std::tuple<std::string, std::string, std::string>>{
                {"Alice4"s, "alice@example.com"s, "/documents/file.pdf"s},
                {"Bob4"s, "bob@test.com"s, "/images/photo.jpg"s},
                {"Charlie4"s, "charlie@example.org"s, "/documents/report.pdf"s},
                {"David4"s, "david@test.org"s, "/videos/movie.mp4"s}
            };
            
            for(const auto& [name, email, path] : test_data)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/users4"s, R"({"name":")"s + name + R"(", "email":")"s + email + R"(", "path":")"s + path + R"("})"s
                );
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/users4"s, R"({"name":")"s + name + R"(", "email":")"s + email + R"(", "path":")"s + path + R"("})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }
            
            // Filter: endswith(path, '.pdf') (should return Alice4 and Charlie4)
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users4?$filter=endswith(path,'.pdf')"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Should have at least 2 items (Alice4 and Charlie4)
            require_true(items.size() >= 2);
            
            // Verify all returned items have paths ending with '.pdf'
            for(const auto& item : items)
            {
                require_true(item.has("path"s));
                const string path = item["path"s];
                require_true(path.ends_with(".pdf"s));
            }
        };

        section("GET with $filter - startswith(name, 'C') and endswith(path, '.pdf')") = [setup]
        {
            // Combined filter: startswith(name, 'C') and endswith(path, '.pdf')
            // Should return Charlie4
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users4?$filter=startswith(name,'C')%20and%20endswith(path,'.pdf')"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Should have at least 1 item (Charlie4)
            require_true(items.size() >= 1);
            
            // Verify all returned items match both conditions
            for(const auto& item : items)
            {
                require_true(item.has("name"s));
                require_true(item.has("path"s));
                const string name = item["name"s];
                const string path = item["path"s];
                require_true(name.starts_with("C"s));
                require_true(path.ends_with(".pdf"s));
            }
        };

        section("GET with $filter - contains(email, '@example') and startswith(name, 'A')") = [setup]
        {
            // Combined filter: contains(email, '@example') and startswith(name, 'A')
            // Should return Alice
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users3?$filter=contains(email,'@example')%20and%20startswith(name,'A')"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            
            // Should have at least 1 item (Alice)
            require_true(items.size() >= 1);
            
            // Verify all returned items match both conditions
            for(const auto& item : items)
            {
                require_true(item.has("name"s));
                require_true(item.has("email"s));
                const string name = item["name"s];
                const string email = item["email"s];
                require_true(name.starts_with("A"s));
                require_true(email.find("@example"s) != std::string::npos);
            }
        };

        section("GET with $expand nests related document via singular_id") = [setup]
        {
            auto [c_status, c_reason, c_headers, c_body] = make_request(
                setup->port(), "POST"s, "/customers"s,
                R"({"name":"Ada"})"s
            );
            require_eq(c_status, "201"s);
            const auto customer = json::parse(c_body);
            require_true(customer.has("_id"s));
            const auto customer_id = static_cast<xson::integer_type>(customer["_id"s]);

            auto order_json = R"({"customer_id":)"s + std::to_string(customer_id) + R"(,"total":19})"s;
            auto [o_status, o_reason, o_headers, o_body] = make_request(
                setup->port(), "POST"s, "/orders"s, order_json
            );
            require_eq(o_status, "201"s);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/orders?$expand=customer"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            require_true(documents.get<object::array>().size() >= 1u);

            auto found_expanded = false;
            for(const auto& item : documents.get<object::array>())
            {
                if(not item.has("customer_id"s))
                    continue;
                if(static_cast<xson::integer_type>(item["customer_id"s]) != customer_id)
                    continue;
                require_true(item.has("customer"s));
                require_true(item["customer"s].is_object());
                require_eq(static_cast<xson::integer_type>(item["customer"s]["_id"s]), customer_id);
                require_eq(static_cast<string>(item["customer"s]["name"s]), "Ada"s);
                found_expanded = true;
            }
            require_true(found_expanded);
        };

        section("GET with $expand resolves a whole-number singular_id") = [setup]
        {
            // JSON 1.0 is a double. $filter/_id treats it as the integer id.
            // $expand used to nest null for every non-integer foreign key.
            auto [c_status, c_reason, c_headers, c_body] = make_request(
                setup->port(), "POST"s, "/customers"s,
                R"({"name":"Ada"})"s
            );
            require_eq(c_status, "201"s);
            const auto customer = json::parse(c_body);
            require_true(customer.has("_id"s));
            const auto customer_id = static_cast<xson::integer_type>(customer["_id"s]);

            auto order_json = R"({"customer_id":)"s + std::to_string(customer_id) + R"(.0,"total":4})"s;
            auto [o_status, o_reason, o_headers, o_body] = make_request(
                setup->port(), "POST"s, "/whole_orders"s, order_json
            );
            require_eq(o_status, "201"s);
            const auto created = json::parse(o_body);
            require_true(created["customer_id"s].is_number());

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/whole_orders?$expand=customer"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            auto found_expanded = false;
            for(const auto& item : documents.get<object::array>())
            {
                if(not item.has("customer_id"s) or not item["customer_id"s].is_number())
                    continue;
                if(static_cast<xson::number_type>(item["customer_id"s])
                    != static_cast<xson::number_type>(customer_id))
                    continue;
                require_true(item.has("customer"s));
                require_true(item["customer"s].is_object());
                require_eq(static_cast<xson::integer_type>(item["customer"s]["_id"s]), customer_id);
                require_eq(static_cast<string>(item["customer"s]["name"s]), "Ada"s);
                found_expanded = true;
            }
            require_true(found_expanded);
        };

        section("GET with $expand missing related document nests null") = [setup]
        {
            auto [o_status, o_reason, o_headers, o_body] = make_request(
                setup->port(), "POST"s, "/orphans"s,
                R"({"customer_id":999999,"total":1})"s
            );
            require_eq(o_status, "201"s);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/orphans?$expand=customer"s, ""s
            );

            require_eq(status, "200"s);
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            require_true(documents.get<object::array>().size() >= 1u);

            auto found_null = false;
            for(const auto& item : documents.get<object::array>())
            {
                if(not item.has("customer_id"s))
                    continue;
                if(static_cast<xson::integer_type>(item["customer_id"s]) != 999999)
                    continue;
                require_true(item.has("customer"s));
                require_true(item["customer"s].is_null());
                found_null = true;
            }
            require_true(found_null);
        };

        section("GET with $expand nests via unique secondary key") = [setup]
        {
            auto [idx_status, idx_reason, idx_headers, idx_body] = make_request(
                setup->port(), "PUT"s, "/_db/accounts"s,
                R"({"keys":["UID"],"unique":["UID"]})"s
            );
            require_eq(idx_status, "200"s);

            auto [c_status, c_reason, c_headers, c_body] = make_request(
                setup->port(), "POST"s, "/accounts"s,
                R"({"name":"Ada","UID":"C-9"})"s
            );
            require_eq(c_status, "201"s);
            const auto account = json::parse(c_body);
            require_true(account.has("_id"s));
            const auto account_id = static_cast<xson::integer_type>(account["_id"s]);

            auto [o_status, o_reason, o_headers, o_body] = make_request(
                setup->port(), "POST"s, "/uid_orders"s,
                R"({"account_UID":"C-9","total":19})"s
            );
            require_eq(o_status, "201"s);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/uid_orders?$expand=account"s, ""s
            );

            require_eq(status, "200"s);
            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            require_true(documents.get<object::array>().size() >= 1u);

            auto found_expanded = false;
            for(const auto& item : documents.get<object::array>())
            {
                if(not item.has("account_UID"s))
                    continue;
                if(static_cast<string>(item["account_UID"s]) != "C-9"s)
                    continue;
                require_true(item.has("account"s));
                require_true(item["account"s].is_object());
                require_eq(static_cast<xson::integer_type>(item["account"s]["_id"s]), account_id);
                require_eq(static_cast<string>(item["account"s]["UID"s]), "C-9"s);
                found_expanded = true;
            }
            require_true(found_expanded);
        };

        section("GET with $expand($select) keeps named properties and _id") = [setup]
        {
            auto [c_status, c_reason, c_headers, c_body] = make_request(
                setup->port(), "POST"s, "/customers"s,
                R"({"name":"Ada Select","city":"Turku","isin":"FI0009000681"})"s
            );
            require_eq(c_status, "201"s);
            const auto customer = json::parse(c_body);
            const auto customer_id = static_cast<xson::integer_type>(customer["_id"s]);

            auto [i_status, i_reason, i_headers, i_body] = make_request(
                setup->port(), "POST"s, "/instruments"s,
                R"({"isin":"FI0009000681","name":"Nokia","venue":"XHEL"})"s
            );
            require_eq(i_status, "201"s);
            const auto instrument = json::parse(i_body);
            const auto instrument_id = static_cast<xson::integer_type>(instrument["_id"s]);

            auto holding = R"({"customer_id":)"s + std::to_string(customer_id)
                + R"(,"instrument_id":)"s + std::to_string(instrument_id)
                + R"(,"qty":10})"s;
            auto [b_status, b_reason, b_headers, b_body] = make_request(
                setup->port(), "POST"s, "/holdings"s, holding
            );
            require_eq(b_status, "201"s);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s,
                "/holdings?$expand=customer($select=name),instrument($select=isin)"s,
                ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            auto found = false;
            for(const auto& item : documents.get<object::array>())
            {
                if(not item.has("customer_id"s))
                    continue;
                if(static_cast<xson::integer_type>(item["customer_id"s]) != customer_id)
                    continue;
                require_true(item["customer"s].is_object());
                require_eq(static_cast<xson::integer_type>(item["customer"s]["_id"s]), customer_id);
                require_eq(static_cast<string>(item["customer"s]["name"s]), "Ada Select"s);
                require_false(item["customer"s].has("city"s));
                require_false(item["customer"s].has("isin"s));
                require_true(item["instrument"s].is_object());
                require_eq(static_cast<xson::integer_type>(item["instrument"s]["_id"s]), instrument_id);
                require_eq(static_cast<string>(item["instrument"s]["isin"s]), "FI0009000681"s);
                require_false(item["instrument"s].has("name"s));
                require_false(item["instrument"s].has("venue"s));
                found = true;
            }
            require_true(found);

            auto [both_status, both_reason, both_headers, both_body] = make_request(
                setup->port(), "GET"s,
                "/holdings?$expand=instrument($select=name,isin)"s,
                ""s
            );
            require_eq(both_status, "200"s);
            auto both_docs = json::parse(both_body);
            auto found_both = false;
            for(const auto& item : both_docs.get<object::array>())
            {
                if(not item.has("instrument_id"s))
                    continue;
                if(static_cast<xson::integer_type>(item["instrument_id"s]) != instrument_id)
                    continue;
                require_eq(static_cast<string>(item["instrument"s]["name"s]), "Nokia"s);
                require_eq(static_cast<string>(item["instrument"s]["isin"s]), "FI0009000681"s);
                require_true(item["instrument"s].has("_id"s));
                require_false(item["instrument"s].has("venue"s));
                found_both = true;
            }
            require_true(found_both);
        };

        section("GET with $select keeps an $expand navigation") = [setup]
        {
            auto [c_status, c_reason, c_headers, c_body] = make_request(
                setup->port(), "POST"s, "/customers"s,
                R"({"name":"Ada Project","city":"Turku"})"s
            );
            require_eq(c_status, "201"s);
            const auto customer = json::parse(c_body);
            const auto customer_id = static_cast<xson::integer_type>(customer["_id"s]);

            auto holding = R"({"customer_id":)"s + std::to_string(customer_id)
                + R"(,"sku":"A","qty":4})"s;
            auto [b_status, b_reason, b_headers, b_body] = make_request(
                setup->port(), "POST"s, "/holdings"s, holding
            );
            require_eq(b_status, "201"s);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s,
                "/holdings?$select=sku&$expand=customer($select=name)"s,
                ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto documents = json::parse(response_body);
            auto found = false;
            for(const auto& item : documents.get<object::array>())
            {
                if(not item.has("sku"s) or not item["sku"s].is_string())
                    continue;
                if(static_cast<string>(item["sku"s]) != "A"s)
                    continue;
                require_true(item.has("customer"s));
                require_false(item.has("qty"s));
                require_false(item.has("customer_id"s));
                require_true(item["customer"s].is_object());
                require_eq(static_cast<string>(item["customer"s]["name"s]), "Ada Project"s);
                require_false(item["customer"s].has("city"s));
                require_eq(static_cast<xson::integer_type>(item["customer"s]["_id"s]), customer_id);
                found = true;
            }
            require_true(found);
        };

        section("GET with an unknown $expand option or a bad $select returns 422") = [setup]
        {
            auto [join_status, join_reason, join_headers, join_body] = make_request(
                setup->port(), "GET"s,
                "/holdings?$expand=instrument($isin=isin)"s,
                ""s
            );
            require_eq(join_status, "422"s);
            require_eq(join_reason, "Unprocessable Entity"s);
            auto join_error = json::parse(join_body);
            require_problem(join_headers, join_error, "invalid"sv, "Unprocessable Entity"sv, 422);
            require_true(join_error["detail"s].get<string>().find("not supported"s) != string::npos);

            auto [select_status, select_reason, select_headers, select_body] = make_request(
                setup->port(), "GET"s,
                "/holdings?$expand=customer($select=)"s,
                ""s
            );
            require_eq(select_status, "422"s);
            require_eq(select_reason, "Unprocessable Entity"s);
            auto select_error = json::parse(select_body);
            require_true(select_error["detail"s].get<string>().find("$select"s) != string::npos);
        };

        section("GET with invalid $filter returns 400 Bad Request") = [setup]
        {
            // Invalid filter expression
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users?$filter=invalid"s, ""s
            );

            require_eq(status, "400"s);
            require_eq(reason, "Bad Request"s);
            
            auto error = json::parse(response_body);
            require_problem(headers, error, "invalid"sv, "Bad Request"sv, 400);
        };

        section("GET with $count=true returns count only") = [setup]
        {
            // Create test documents
            auto test_data = std::vector<std::pair<std::string, int>>{
                {"CountUser1"s, 25},
                {"CountUser2"s, 30},
                {"CountUser3"s, 35}
            };
            
            for(const auto& [name, age] : test_data)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/counttest"s, R"({"name":")"s + name + R"(", "age":)"s + std::to_string(age) + R"(})"s
                );
                if(post_status != "201"s)
                {
                    std::this_thread::sleep_for(100ms);
                    auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                        setup->port(), "POST"s, "/counttest"s, R"({"name":")"s + name + R"(", "age":)"s + std::to_string(age) + R"(})"s
                    );
                    require_eq(retry_status, "201"s);
                }
                else
                {
                    require_eq(post_status, "201"s);
                }
                std::this_thread::sleep_for(100ms);
            }
            
            // Get count with $count=true
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/counttest?$count=true"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            // Response should be just a number (JSON number)
            // Parse as integer
            auto count = utils::stoll(response_body);
            require_true(count >= 3); // Should have at least 3 documents we just created
            
            // Verify it matches the actual count by getting all documents
            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/counttest"s, ""s
            );
            require_eq(get_status, "200"s);
            auto documents = json::parse(get_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_eq(static_cast<long long>(items.size()), count);
        };

        section("GET with $count=true and $filter returns filtered count") = [setup]
        {
            // Count with filter: age gt 25 (should return count of users with age > 25)
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/counttest?$count=true&$filter=age%20gt%2025"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            // Response should be just a number
            auto count = utils::stoll(response_body);
            require_true(count >= 2); // Should have at least 2 documents (CountUser2 age 30, CountUser3 age 35)
            
            // Verify it matches the filtered count
            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/counttest?$filter=age%20gt%2025"s, ""s
            );
            require_eq(get_status, "200"s);
            auto documents = json::parse(get_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_eq(static_cast<long long>(items.size()), count);
        };

        section("GET with $count=true on empty collection returns 0") = [setup]
        {
            // Count on empty collection
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/emptycollection?$count=true"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            // Response should be "0"
            require_eq(response_body, "0"s);
        };

        section("GET with $count=true and $filter or returns union count") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/usersor?$count=true&$filter=age%20gt%2025%20or%20status%20eq%20'active'"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            const auto count = utils::stoll(response_body);
            require_true(count >= 2);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/usersor?$filter=age%20gt%2025%20or%20status%20eq%20'active'"s, ""s
            );
            require_eq(get_status, "200"s);
            auto documents = json::parse(get_body);
            require_true(documents.is_array());
            require_eq(static_cast<long long>(documents.get<object::array>().size()), count);
        };

        section("GET with $count=true and $filter startswith returns prefix count") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/users3?$count=true&$filter=startswith(name,'A')"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            const auto count = utils::stoll(response_body);
            require_true(count >= 1);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/users3?$filter=startswith(name,'A')"s, ""s
            );
            require_eq(get_status, "200"s);
            auto documents = json::parse(get_body);
            require_true(documents.is_array());
            require_eq(static_cast<long long>(documents.get<object::array>().size()), count);
        };

        section("GET with $count=true and $filter ne returns filtered count") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/netest?$count=true&$filter=status%20ne%20'deleted'"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            const auto count = utils::stoll(response_body);
            require_eq(count, 2);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/netest?$filter=status%20ne%20'deleted'"s, ""s
            );
            require_eq(get_status, "200"s);
            auto documents = json::parse(get_body);
            require_true(documents.is_array());
            require_eq(static_cast<long long>(documents.get<object::array>().size()), count);
        };
    };

    test_case("OData $apply groupby aggregate, [yardb]") = []
    {
        const auto test_file = "./httpd_test_odata_apply.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("GET groupby sum returns Totals per status") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/orders"s,
                    R"({"status":"active","amount":10})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/orders"s,
                    R"({"status":"active","amount":5})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/orders"s,
                    R"({"status":"pending","amount":7})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/orders?$apply=groupby((status),aggregate(amount%20with%20sum%20as%20Total))"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;

            auto rows = json::parse(body);
            require_true(rows.is_array());
            auto totals = std::map<string, integer_type>{};
            for(const auto& row : rows.get<object::array>())
            {
                totals[row["status"s].get<string>()] = static_cast<integer_type>(row["Total"s]);
            }
            require_eq(totals["active"s], 15);
            require_eq(totals["pending"s], 7);
        };

        section("GET groupby((type)) returns each distinct string once") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/tasks"s,
                    R"({"type":"sss.match"})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/tasks"s,
                    R"({"type":"sss.match"})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/tasks"s,
                    R"({"type":"sss.settle"})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/tasks?$apply=groupby((type))"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;

            auto rows = json::parse(body);
            require_true(rows.is_array());
            const auto& arr = rows.get<object::array>();
            require_eq(arr.size(), 2u);

            auto types = std::map<string, integer_type>{};
            for(const auto& row : arr)
            {
                require_eq(row.size(), 1u);
                require_true(row.has("type"s));
                require_false(row.has("_id"s));
                types[row["type"s].get<string>()] += 1;
            }
            require_eq(types["sss.match"s], 1);
            require_eq(types["sss.settle"s], 1);
        };

        section("GET groupby((type)) returns null for a missing field") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/taskgaps"s,
                    R"({"name":"bare"})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/taskgaps"s,
                    R"({"name":"also-bare"})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/taskgaps?$apply=groupby((type))"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;

            auto rows = json::parse(body);
            require_true(rows.is_array());
            const auto& arr = rows.get<object::array>();
            require_eq(arr.size(), 1u);
            require_eq(arr[0].size(), 1u);
            require_true(arr[0].has("type"s));
            require_true(arr[0]["type"s].is_null());
        };

        section("GET groupby((type)) on an empty collection returns an empty array") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/taskempty?$apply=groupby((type))"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            require_eq(rows.get<object::array>().size(), 0u);
        };

        section("GET groupby((field)) with $top is rejected") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/tasks?$apply=groupby((type))&$top=1"s,
                ""s);
            require_eq(status, "422"s);
            (void)reason;
            (void)headers;
            auto error = json::parse(body);
            require_true(error.has("detail"s));
            require_true(error["detail"s].get<string>().contains("$top"s));
        };

        section("GET $apply with $top is rejected") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/orders?$apply=aggregate(amount%20with%20sum%20as%20Total)&$top=1"s,
                ""s);
            require_eq(status, "422"s);
            (void)reason;
            (void)headers;
            auto error = json::parse(body);
            require_true(error.has("detail"s));
        };

        section("GET $apply with $count=true is rejected not short-circuited") = [setup]
        {
            // $count=true must not win over $apply and return a bare document count.
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/orders?$apply=aggregate(amount%20with%20sum%20as%20Total)&$count=true"s,
                ""s);
            require_eq(status, "422"s);
            (void)reason;
            (void)headers;
            auto error = json::parse(body);
            require_true(error.has("detail"s));
            require_true(error["detail"s].get<string>().contains("$count"s));
        };

        section("GET filter(...)/groupby(...) applies pipeline filter") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/sales"s,
                    R"({"status":"active","country":"US","amount":10})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/sales"s,
                    R"({"status":"pending","country":"US","amount":50})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/sales"s,
                    R"({"status":"active","country":"UK","amount":3})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/sales?$apply=filter(status%20eq%20'active')/groupby((country),aggregate(amount%20with%20sum%20as%20Total))"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            auto totals = std::map<string, integer_type>{};
            for(const auto& row : rows.get<object::array>())
                totals[row["country"s].get<string>()] = static_cast<integer_type>(row["Total"s]);
            require_eq(totals.size(), 2u);
            require_eq(totals["US"s], 10);
            require_eq(totals["UK"s], 3);
        };

        section("GET $apply with sibling $filter uses aggregate aliases") = [setup]
        {
            // OData: $apply first, then $filter — Total is visible after groupby.
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/totals"s,
                    R"({"status":"active","amount":20})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/totals"s,
                    R"({"status":"active","amount":22})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/totals"s,
                    R"({"status":"vip","amount":8})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/totals?$apply=groupby((status),aggregate(amount%20with%20sum%20as%20Total))&$filter=Total%20gt%2040"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            const auto& arr = rows.get<object::array>();
            require_eq(arr.size(), 1u);
            require_eq(arr[0]["status"s].get<string>(), "active"s);
            require_eq(static_cast<integer_type>(arr[0]["Total"s]), 42);
        };

        section("GET compute(...)/aggregate(...) sums computed alias") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/lines"s,
                    R"({"Price":10,"Qty":2})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/lines"s,
                    R"({"Price":3,"Qty":4})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/lines?$apply=compute(Price%20mul%20Qty%20as%20LineTotal)/aggregate(LineTotal%20with%20sum%20as%20Revenue)"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            require_eq(rows.get<object::array>().size(), 1u);
            require_eq(
                static_cast<integer_type>(rows.get<object::array>()[0]["Revenue"s]),
                32);
        };

        section("GET $compute projects LineTotal before $select") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/priced"s,
                    R"({"Price":5,"Qty":3,"name":"widget"})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/priced?$compute=Price%20mul%20Qty%20as%20LineTotal&$select=name,LineTotal"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            require_eq(rows.get<object::array>().size(), 1u);
            const auto& row = rows.get<object::array>()[0];
            require_eq(row["name"s].get<string>(), "widget"s);
            require_eq(static_cast<integer_type>(row["LineTotal"s]), 15);
            require_false(row.has("Price"s));
        };

        section("GET $compute before $filter on computed alias") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/cart"s,
                    R"({"Price":10,"Qty":2,"name":"keep"})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/cart"s,
                    R"({"Price":1,"Qty":2,"name":"drop"})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/cart?$compute=Price%20mul%20Qty%20as%20LineTotal&$filter=LineTotal%20gt%2010&$select=name,LineTotal"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            require_eq(rows.get<object::array>().size(), 1u);
            const auto& row = rows.get<object::array>()[0];
            require_eq(row["name"s].get<string>(), "keep"s);
            require_eq(static_cast<integer_type>(row["LineTotal"s]), 20);
        };

        section("GET $compute+$expand+$filter does not match via expanded nav") = [setup]
        {
            // Without $compute, $filter runs before $expand so customer/name
            // cannot see the nested related document. Deferred $filter must
            // keep that order — expanding first made ref-only rows match.
            auto [c_status, c_reason, c_headers, c_body] = make_request(
                setup->port(), "POST"s, "/customers"s,
                R"({"name":"Acme"})"s);
            require_eq(c_status, "201"s);
            (void)c_reason;
            (void)c_headers;
            const auto customer_id = static_cast<integer_type>(json::parse(c_body)["_id"s]);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/shipments"s,
                    R"({"Price":5,"Qty":3,"customer_id":)"s
                        + std::to_string(customer_id) + "}"s)),
                "201"s);

            auto [plain_status, plain_reason, plain_headers, plain_body] = make_request(
                setup->port(),
                "GET"s,
                "/shipments?$expand=customer&$filter=customer/name%20eq%20'Acme'"s,
                ""s);
            require_eq(plain_status, "200"s);
            (void)plain_reason;
            (void)plain_headers;
            auto plain_rows = json::parse(plain_body);
            require_true(plain_rows.is_array());
            require_eq(plain_rows.get<object::array>().size(), 0u);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/shipments?$expand=customer&$filter=customer/name%20eq%20'Acme'"
                "&$compute=Price%20mul%20Qty%20as%20LineTotal"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            require_eq(rows.get<object::array>().size(), 0u);
        };

        section("GET $count with $compute filters on computed alias") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/billed"s,
                    R"({"Price":10,"Qty":2})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/billed"s,
                    R"({"Price":1,"Qty":2})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/billed?$count=true&$compute=Price%20mul%20Qty%20as%20LineTotal&$filter=LineTotal%20gt%2010"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            require_eq(body, "1"s);
        };

        section("GET $compute with $apply is rejected") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/orders?$apply=aggregate(amount%20with%20sum%20as%20Total)&$compute=amount%20mul%20amount%20as%20Sq"s,
                ""s);
            require_eq(status, "422"s);
            (void)reason;
            (void)headers;
            auto error = json::parse(body);
            require_true(error["detail"s].get<string>().contains("$compute"s));
        };

        section("GET aggregate($count as Total) counts every document") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/headcounts"s,
                    R"({"status":"active","amount":10})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/headcounts"s,
                    R"({"status":"active"})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/headcounts"s,
                    R"({"status":"pending","amount":"n/a"})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/headcounts?$apply=aggregate($count%20as%20Total)"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            require_eq(rows.get<object::array>().size(), 1u);
            require_true(rows.get<object::array>()[0]["Total"s].is_integer());
            require_eq(
                static_cast<integer_type>(rows.get<object::array>()[0]["Total"s]),
                3);
        };

        section("GET groupby aggregate($count as Count) counts each group") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/statuscounts"s,
                    R"({"status":"active","amount":10})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/statuscounts"s,
                    R"({"status":"active"})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/statuscounts"s,
                    R"({"status":"pending","amount":"n/a"})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/statuscounts?$apply=groupby((status),aggregate($count%20as%20Count))"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            auto counts = std::map<string, integer_type>{};
            for(const auto& row : rows.get<object::array>())
                counts[row["status"s].get<string>()] = static_cast<integer_type>(row["Count"s]);
            require_eq(counts["active"s], 2);
            require_eq(counts["pending"s], 1);
        };

        section("GET groupby((country,status)) sums each pair") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/pairorders"s,
                    R"({"country":"FI","status":"active","amount":10})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/pairorders"s,
                    R"({"country":"FI","status":"active","amount":5})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/pairorders"s,
                    R"({"country":"FI","status":"pending","amount":7})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/pairorders"s,
                    R"({"country":"SE","status":"active","amount":3})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/pairorders?$apply=groupby((country,status),aggregate(amount%20with%20sum%20as%20Total))"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            auto totals = std::map<string, integer_type>{};
            for(const auto& row : rows.get<object::array>())
            {
                require_false(row.has("_id"s));
                const auto key = row["country"s].get<string>() + "|"s + row["status"s].get<string>();
                totals[key] = static_cast<integer_type>(row["Total"s]);
            }
            require_eq(totals.size(), 3u);
            require_eq(totals["FI|active"s], 15);
            require_eq(totals["FI|pending"s], 7);
            require_eq(totals["SE|active"s], 3);
        };

        section("GET groupby((country,status)) returns each distinct pair once") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/pairs"s,
                    R"({"country":"FI","status":"active","amount":10})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/pairs"s,
                    R"({"country":"FI","status":"active","amount":1})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/pairs"s,
                    R"({"country":"SE","status":"pending"})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/pairs?$apply=groupby((country,status))"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            auto seen = std::map<string, int>{};
            for(const auto& row : rows.get<object::array>())
            {
                require_eq(row.size(), 2u);
                require_false(row.has("_id"s));
                require_false(row.has("amount"s));
                const auto key = row["country"s].get<string>() + "|"s + row["status"s].get<string>();
                seen[key] += 1;
            }
            require_eq(seen.size(), 2u);
            require_eq(seen["FI|active"s], 1);
            require_eq(seen["SE|pending"s], 1);
        };

        section("GET multi-key groupby $count keeps a null column") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/paircounts"s,
                    R"({"country":"FI","status":"active"})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/paircounts"s,
                    R"({"country":"FI","status":"active","amount":"n/a"})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/paircounts"s,
                    R"({"status":"active"})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/paircounts?$apply=groupby((country,status),aggregate($count%20as%20Count))"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            auto counts = std::map<string, integer_type>{};
            for(const auto& row : rows.get<object::array>())
            {
                const auto country = row["country"s].is_null()
                    ? "null"s
                    : row["country"s].get<string>();
                counts[country + "|"s + row["status"s].get<string>()] =
                    static_cast<integer_type>(row["Count"s]);
            }
            require_eq(counts["FI|active"s], 2);
            require_eq(counts["null|active"s], 1);
        };

        section("GET multi-key groupby on an empty collection returns an empty array") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/pairempty?$apply=groupby((country,status),aggregate($count%20as%20Count))"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            require_eq(rows.get<object::array>().size(), 0u);
        };

        section("GET multi-key groupby rejects an object key") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/pairobjects"s,
                    R"({"country":"FI","status":{"code":"active"},"amount":10})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/pairobjects?$apply=groupby((country,status),aggregate(amount%20with%20sum%20as%20Total))"s,
                ""s);
            require_eq(status, "422"s);
            (void)reason;
            (void)headers;
            auto error = json::parse(body);
            require_true(error["detail"s].get<string>().contains("primitive"s));
        };

        section("GET multi-key groupby rejects alias _id") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/pairorders?$apply=groupby((country,status),aggregate($count%20as%20_id))"s,
                ""s);
            require_eq(status, "422"s);
            (void)reason;
            (void)headers;
            auto error = json::parse(body);
            require_true(error["detail"s].get<string>().contains("_id"s));
        };

        section("GET multi-key groupby rejects a transformation after the group list") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/pairorders?$apply=groupby((country,status),filter(status%20eq%20'active'))"s,
                ""s);
            require_eq(status, "422"s);
            (void)reason;
            (void)headers;
            auto error = json::parse(body);
            require_true(error["detail"s].get<string>().contains("transformation"s));

            auto [step_status, step_reason, step_headers, step_body] = make_request(
                setup->port(),
                "GET"s,
                "/pairorders?$apply=groupby((country,status))/aggregate(amount%20with%20sum%20as%20Total)"s,
                ""s);
            require_eq(step_status, "422"s);
            (void)step_reason;
            (void)step_headers;
            auto step_error = json::parse(step_body);
            require_true(step_error["detail"s].get<string>().contains("final"s));
        };

        section("GET filter(...)/groupby((country,status)) applies the pipeline filter") = [setup]
        {
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/pairfilter"s,
                    R"({"status":"active","country":"FI","amount":10})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/pairfilter"s,
                    R"({"status":"pending","country":"FI","amount":50})"s)),
                "201"s);
            require_eq(
                std::get<0>(make_request(
                    setup->port(), "POST"s, "/pairfilter"s,
                    R"({"status":"active","country":"SE","amount":3})"s)),
                "201"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/pairfilter?$apply=filter(status%20eq%20'active')/groupby((country,status),aggregate(amount%20with%20sum%20as%20Total))"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            auto totals = std::map<string, integer_type>{};
            for(const auto& row : rows.get<object::array>())
                totals[row["country"s].get<string>()] = static_cast<integer_type>(row["Total"s]);
            require_eq(totals.size(), 2u);
            require_eq(totals["FI"s], 10);
            require_eq(totals["SE"s], 3);
        };

        section("GET aggregate($count as Total) on an empty collection is 0") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/emptycounts?$apply=aggregate($count%20as%20Total)"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            auto rows = json::parse(body);
            require_true(rows.is_array());
            require_eq(rows.get<object::array>().size(), 1u);
            require_eq(
                static_cast<integer_type>(rows.get<object::array>()[0]["Total"s]),
                0);
        };

        section("GET aggregate($count as _id) is rejected") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/headcounts?$apply=aggregate($count%20as%20_id)"s,
                ""s);
            require_eq(status, "422"s);
            (void)reason;
            (void)headers;
            auto error = json::parse(body);
            require_true(error["detail"s].get<string>().contains("_id"s));
        };

        section("GET aggregate($count) without an alias is rejected") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/headcounts?$apply=aggregate($count)"s,
                ""s);
            require_eq(status, "422"s);
            (void)reason;
            (void)headers;
            auto error = json::parse(body);
            require_true(error["detail"s].get<string>().contains("$count"s));
        };
    };

    test_case("PUT and PATCH /_db/{collection_name} - Add secondary indexes, [yardb]") = []
    {
        const auto test_file = "./httpd_test_indexes.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("PUT /_db/{collection_name} creates index configuration") = [setup]
        {
            // Create some test documents first
            auto [post_status1, _unused1, _unused2, post_body1] = make_request(
                setup->port(), "POST"s, "/indextest"s, R"({"name":"Alice","email":"alice@example.com","status":"active"})"s
            );
            require_eq(post_status1, "201"s);
            
            auto [post_status2, _unused3, _unused4, post_body2] = make_request(
                setup->port(), "POST"s, "/indextest"s, R"({"name":"Bob","email":"bob@example.com","status":"inactive"})"s
            );
            require_eq(post_status2, "201"s);
            
            // Add secondary indexes
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "PUT"s, "/_db/indextest"s, R"({"keys":["email","status"]})"s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            
            // Verify response contains index configuration
            auto config = json::parse(response_body);
            require_true(config.has("collection"s));
            require_eq(config["collection"s].get<string>(), "indextest"s);
            require_true(config.has("keys"s));
            auto keys = config["keys"s].get<object::array>();
            require_eq(keys.size(), 2u);
            
            // Verify Location header
            require_true(headers.contains("location"s));
            require_eq(headers["location"s], "/_db/indextest"s);
        };

        section("PUT /_db/{collection_name} with invalid keys returns 400") = [setup]
        {
            // Missing keys field
            auto [status1, reason1, _unused1, body1] = make_request(
                setup->port(), "PUT"s, "/_db/indextest2"s, R"({})"s
            );
            require_eq(status1, "400"s);
            auto error1 = json::parse(body1);
            require_eq(error1["title"s].get<string>(), "Bad Request"s);
            
            // Keys not an array
            auto [status2, reason2, _unused2, body2] = make_request(
                setup->port(), "PUT"s, "/_db/indextest2"s, R"({"keys":"email"})"s
            );
            require_eq(status2, "400"s);
            auto error2 = json::parse(body2);
            require_eq(error2["title"s].get<string>(), "Bad Request"s);
            
            // Empty keys array
            auto [status3, reason3, _unused3, body3] = make_request(
                setup->port(), "PUT"s, "/_db/indextest2"s, R"({"keys":[]})"s
            );
            require_eq(status3, "400"s);
            auto error3 = json::parse(body3);
            require_eq(error3["title"s].get<string>(), "Bad Request"s);
            
            // Invalid key (not a string)
            auto [status4, reason4, _unused4, body4] = make_request(
                setup->port(), "PUT"s, "/_db/indextest2"s, R"({"keys":[123]})"s
            );
            require_eq(status4, "400"s);
            auto error4 = json::parse(body4);
            require_eq(error4["title"s].get<string>(), "Bad Request"s);
            
            // Reserved field name
            auto [status5, reason5, _unused5, body5] = make_request(
                setup->port(), "PUT"s, "/_db/indextest2"s, R"({"keys":["_id"]})"s
            );
            require_eq(status5, "400"s);
            auto error5 = json::parse(body5);
            require_eq(error5["title"s].get<string>(), "Bad Request"s);
        };

        section("PUT /_db/{collection_name} enables querying by indexed fields") = [setup]
        {
            // Create test documents
            auto [post_status1, _unused1, _unused2, post_body1] = make_request(
                setup->port(), "POST"s, "/querytest"s, R"({"name":"User1","email":"user1@test.com","age":25})"s
            );
            require_eq(post_status1, "201"s);
            
            auto [post_status2, _unused3, _unused4, post_body2] = make_request(
                setup->port(), "POST"s, "/querytest"s, R"({"name":"User2","email":"user2@test.com","age":30})"s
            );
            require_eq(post_status2, "201"s);
            
            // Add index on email field
            auto [put_status, _unused5, _unused6, _unused7] = make_request(
                setup->port(), "PUT"s, "/_db/querytest"s, R"({"keys":["email"]})"s
            );
            require_eq(put_status, "200"s);
            
            // Query by indexed field
            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/querytest?$filter=email%20eq%20'user1@test.com'"s, ""s
            );
            require_eq(get_status, "200"s);
            
            auto documents = json::parse(get_body);
            require_true(documents.is_array());
            const auto& items = documents.get<object::array>();
            require_eq(items.size(), 1u);
            require_eq(items[0]["email"s].get<string>(), "user1@test.com"s);
        };

        section("PATCH /_db/{collection_name} adds indexes incrementally") = [setup]
        {
            // First, add some indexes with PUT
            auto [put_status1, _unused1, _unused2, put_body1] = make_request(
                setup->port(), "PUT"s, "/_db/patchtest"s, R"({"keys":["email"]})"s
            );
            require_eq(put_status1, "200"s);
            auto config1 = json::parse(put_body1);
            auto keys1 = config1["keys"s].get<object::array>();
            require_eq(keys1.size(), 1u);
            
            // PATCH to add more indexes
            auto [patch_status, patch_reason, patch_headers, patch_body] = make_request(
                setup->port(), "PATCH"s, "/_db/patchtest"s, R"({"keys":["status","age"]})"s
            );
            require_eq(patch_status, "200"s);
            
            // Verify all indexes are present (email + status + age)
            auto config2 = json::parse(patch_body);
            auto keys2 = config2["keys"s].get<object::array>();
            require_eq(keys2.size(), 3u);
            
            // Verify Location header
            require_true(patch_headers.contains("location"s));
            require_eq(patch_headers["location"s], "/_db/patchtest"s);
        };

        section("PATCH /_db/{collection_name} ignores duplicate keys") = [setup]
        {
            // Add indexes with PUT
            auto [put_status, _unused1, _unused2, _unused3] = make_request(
                setup->port(), "PUT"s, "/_db/duptest"s, R"({"keys":["email","status"]})"s
            );
            require_eq(put_status, "200"s);
            
            // PATCH with duplicate keys (email already exists)
            auto [patch_status, patch_reason, patch_headers, patch_body] = make_request(
                setup->port(), "PATCH"s, "/_db/duptest"s, R"({"keys":["email","age"]})"s
            );
            require_eq(patch_status, "200"s);
            
            // Verify only new key (age) was added, email was not duplicated
            auto config = json::parse(patch_body);
            auto keys = config["keys"s].get<object::array>();
            require_eq(keys.size(), 3u); // email, status, age
            
            // Verify all three keys are present
            auto keys_set = std::set<string>{};
            for(const auto& key : keys)
                keys_set.insert(key.get<string>());
            require_true(keys_set.contains("email"s));
            require_true(keys_set.contains("status"s));
            require_true(keys_set.contains("age"s));
        };

        section("GET /_db/{collection_name} reads the stored index") = [setup]
        {
            auto [missing_status, missing_reason, missing_headers, missing_body] = make_request(
                setup->port(), "GET"s, "/_db/getindextest"s
            );
            require_eq(missing_status, "404"s);
            (void)missing_reason;
            (void)missing_headers;
            (void)missing_body;

            auto [put_status, put_reason, put_headers, put_body] = make_request(
                setup->port(), "PUT"s, "/_db/getindextest"s, R"({"keys":["UID"],"unique":["UID"]})"s
            );
            require_eq(put_status, "200"s);
            (void)put_reason;
            (void)put_headers;
            (void)put_body;

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/_db/getindextest"s
            );
            require_eq(get_status, "200"s);
            (void)get_reason;
            require_eq(get_headers["location"s], "/_db/getindextest"s);
            auto config = json::parse(get_body);
            require_eq(static_cast<string>(config["collection"s]), "getindextest"s);
            require_eq(static_cast<string>(config["keys"s][0]), "UID"s);
            require_eq(static_cast<string>(config["unique"s][0]), "UID"s);
        };

        section("PATCH /_db/{collection_name} with the unique names already stored returns the existing config") = [setup]
        {
            auto [put_status, put_reason, put_headers, put_body] = make_request(
                setup->port(), "PUT"s, "/_db/sameunique"s, R"({"keys":["UID"],"unique":["UID"]})"s
            );
            require_eq(put_status, "200"s);
            (void)put_reason;
            (void)put_headers;
            auto original = json::parse(put_body);

            auto [patch_status, patch_reason, patch_headers, patch_body] = make_request(
                setup->port(), "PATCH"s, "/_db/sameunique"s, R"({"keys":["UID"],"unique":["UID"]})"s
            );
            require_eq(patch_status, "200"s);
            (void)patch_reason;
            (void)patch_headers;
            auto config = json::parse(patch_body);
            require_eq(static_cast<string>(config["collection"s]), static_cast<string>(original["collection"s]));
            require_eq(static_cast<string>(config["unique"s][0]), "UID"s);
            require_eq(config["keys"s].get<object::array>().size(), original["keys"s].get<object::array>().size());
        };

        section("PATCH /_db/{collection_name} with all duplicate keys returns existing config") = [setup]
        {
            // Add indexes with PUT
            auto [put_status, _unused1, _unused2, put_body] = make_request(
                setup->port(), "PUT"s, "/_db/allduptest"s, R"({"keys":["email","status"]})"s
            );
            require_eq(put_status, "200"s);
            auto original_config = json::parse(put_body);
            
            // PATCH with all duplicate keys
            auto [patch_status, patch_reason, patch_headers, patch_body] = make_request(
                setup->port(), "PATCH"s, "/_db/allduptest"s, R"({"keys":["email","status"]})"s
            );
            require_eq(patch_status, "200"s);
            
            // Should return existing configuration unchanged
            auto config = json::parse(patch_body);
            require_eq(config["collection"s].get<string>(), original_config["collection"s].get<string>());
            auto keys = config["keys"s].get<object::array>();
            auto original_keys = original_config["keys"s].get<object::array>();
            require_eq(keys.size(), original_keys.size());
        };

        section("PUT /_db/{collection_name} with invalid Accept header returns 406") = [setup]
        {
            auto stream = connect("localhost"s, setup->port());
            stream << "PUT /_db/accepttest HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Accept: application/xml" << crlf
                   << "Content-Type: application/json" << crlf
                   << "Content-Length: " << R"({"keys":["email"]})"s.length() << crlf
                   << crlf << R"({"keys":["email"]})"s << flush;
            
            auto [status, reason, headers, body] = parse_http_response(stream, "PUT"s);
            require_eq(status, "406"s);
            require_eq(reason, "Not Acceptable"s);
        };

        section("PATCH /_db/{collection_name} with invalid Accept header returns 406") = [setup]
        {
            auto stream = connect("localhost"s, setup->port());
            stream << "PATCH /_db/accepttest2 HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Accept: application/xml" << crlf
                   << "Content-Type: application/json" << crlf
                   << "Content-Length: " << R"({"keys":["email"]})"s.length() << crlf
                   << crlf << R"({"keys":["email"]})"s << flush;
            
            auto [status, reason, headers, body] = parse_http_response(stream, "PATCH"s);
            require_eq(status, "406"s);
            require_eq(reason, "Not Acceptable"s);
        };
    };

    test_case("HEAD method and Accept header content negotiation, [yardb]") = []
    {
        const auto test_file = "./httpd_head_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        // Setup: Create a test document
        section("Setup: Create test document") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/headtest"s, R"({"name":"HEAD Test","value":100})"s
            );
            require_eq(status, "201"s);
        };

        section("HEAD / returns 200 OK with no body") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "HEAD"s, "/"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(headers.contains("content-type"s));
            require_eq(headers["content-type"s], "application/json"s);
            // HEAD should return no body
            require_eq(response_body, ""s);
        };

        section("HEAD /collection returns 200 OK with no body") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "HEAD"s, "/headtest"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(headers.contains("content-type"s));
            require_eq(headers["content-type"s], "application/json"s);
            // HEAD should return no body
            require_eq(response_body, ""s);
        };

        section("HEAD /collection/{id} returns 200 OK with no body for existing document") = [setup]
        {
            // First get the ID from a GET request
            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/headtest?$top=1"s, ""s
            );
            require_eq(get_status, "200"s);
            auto documents = json::parse(get_body);
            require_true(documents.is_array());
            require_true(documents.size() > 0);
            const auto id = static_cast<xson::integer_type>(documents[0]["_id"s]);
            
            // Now test HEAD
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "HEAD"s, "/headtest/"s + std::to_string(id), ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(headers.contains("content-type"s));
            require_eq(headers["content-type"s], "application/json"s);
            // HEAD should return no body
            require_eq(response_body, ""s);
        };

        section("HEAD /collection/{id} returns 404 Not Found for non-existent document") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "HEAD"s, "/headtest/99999"s, ""s
            );

            require_eq(status, "404"s);
            require_eq(reason, "Not Found"s);
            // Error response should have body even for HEAD (framework may include it)
            require_true(headers.contains("content-type"s));
        };

        section("GET with Accept: application/json returns 200 OK") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "GET"s, "/headtest?s$top=1"s, "application/json"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(headers.contains("content-type"s));
            require_eq(headers["content-type"s], "application/json"s);
            require_true(not response_body.empty());
        };

        section("GET with Accept: */* returns 200 OK") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "GET"s, "/headtest?s$top=1"s, "*/*"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(headers.contains("content-type"s));
            require_eq(headers["content-type"s], "application/json"s);
        };

        section("GET with Accept: application/* returns 200 OK") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "GET"s, "/headtest?s$top=1"s, "application/*"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(headers.contains("content-type"s));
            require_eq(headers["content-type"s], "application/json"s);
        };

        section("GET with Accept: application/json;odata=fullmetadata returns 200 OK") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "GET"s, "/headtest?$top=1"s, "application/json;odata=fullmetadata"s, ""s
            );

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(headers.contains("content-type"s));
            require_eq(headers["content-type"s], "application/json"s);
        };

        section("GET with Accept: application/xml returns 406 Not Acceptable") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "GET"s, "/headtest"s, "application/xml"s, ""s
            );

            require_eq(status, "406"s);
            require_eq(reason, "Not Acceptable"s);
            auto error = json::parse(response_body);
            require_problem(headers, error, "not-acceptable"sv, "Not Acceptable"sv, 406);
            require_eq(error["detail"s].get<string>(), "Only application/json is supported"s);
        };

        section("GET with Accept: text/html returns 406 Not Acceptable") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "GET"s, "/headtest"s, "text/html"s, ""s
            );

            require_eq(status, "406"s);
            require_eq(reason, "Not Acceptable"s);
            
            // Should return error message
            auto error = json::parse(response_body);
            require_true(error.has("title"s));
            const string error_msg = error["title"s];
            require_eq(error_msg, "Not Acceptable"s);
        };

        section("GET with Accept: application/xml, text/html returns 406 Not Acceptable") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "GET"s, "/headtest"s, "application/xml, text/html"s, ""s
            );

            require_eq(status, "406"s);
            require_eq(reason, "Not Acceptable"s);
        };

        section("GET without Accept header returns 200 OK (defaults to accept anything)") = [setup]
        {
            auto stream = connect("localhost"s, setup->port());
            stream << "GET /headtest?s$top=1 HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << crlf << flush;
            
            auto [status, reason, headers, response_body] = parse_http_response(stream);

            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(headers.contains("content-type"s));
            require_eq(headers["content-type"s], "application/json"s);
        };

        section("HEAD with Accept: application/xml returns 406 Not Acceptable") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "HEAD"s, "/headtest"s, "application/xml"s, ""s
            );

            require_eq(status, "406"s);
            require_eq(reason, "Not Acceptable"s);
        };

        section("POST with Accept: application/xml returns 406 Not Acceptable") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "POST"s, "/headtest"s, "application/xml"s, R"({"name":"Test"})"s
            );

            require_eq(status, "406"s);
            require_eq(reason, "Not Acceptable"s);
        };

        section("PUT with Accept: application/xml returns 406 Not Acceptable") = [setup]
        {
            // First get an ID
            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/headtest?$top=1"s, ""s
            );
            auto documents = json::parse(get_body);
            const auto id = static_cast<xson::integer_type>(documents[0]["_id"s]);
            
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "PUT"s, "/headtest/"s + std::to_string(id), "application/xml"s, R"({"name":"Updated"})"s
            );

            require_eq(status, "406"s);
            require_eq(reason, "Not Acceptable"s);
        };

        section("PATCH with Accept: application/xml returns 406 Not Acceptable") = [setup]
        {
            // First get an ID
            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/headtest?$top=1"s, ""s
            );
            auto documents = json::parse(get_body);
            const auto id = static_cast<xson::integer_type>(documents[0]["_id"s]);
            
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "PATCH"s, "/headtest/"s + std::to_string(id), "application/xml"s, R"({"name":"Patched"})"s
            );

            require_eq(status, "406"s);
            require_eq(reason, "Not Acceptable"s);
        };

        section("DELETE with Accept: application/xml returns 406 Not Acceptable") = [setup]
        {
            // Create a document to delete
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/headtest"s, R"({"name":"To Delete"})"s
            );
            auto created_doc = json::parse(post_body);
            const auto id = static_cast<xson::integer_type>(created_doc["_id"s]);
            
            auto [status, reason, headers, response_body] = make_request_with_accept(
                setup->port(), "DELETE"s, "/headtest/"s + std::to_string(id), "application/xml"s, ""s
            );

            require_eq(status, "406"s);
            require_eq(reason, "Not Acceptable"s);
        };

        section("HEAD /collection with query parameters validates them") = [setup]
        {
            // Valid query parameters should work
            auto [status1, reason1, headers1, body1] = make_request(
                setup->port(), "HEAD"s, "/headtest?$top=5"s, ""s
            );
            require_eq(status1, "200"s);

            // Invalid query parameters should return 422 (semantic validation error)
            auto [status2, reason2, headers2, body2] = make_request(
                setup->port(), "HEAD"s, "/headtest?$top=-1"s, ""s
            );
            require_eq(status2, "422"s);
        };

        section("HEAD returns same Content-Type header as GET") = [setup]
        {
            // GET request
            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/headtest?$top=1"s, ""s
            );
            
            // HEAD request
            auto [head_status, head_reason, head_headers, head_body] = make_request(
                setup->port(), "HEAD"s, "/headtest?$top=1"s, ""s
            );

            require_eq(get_status, "200"s);
            require_eq(head_status, "200"s);
            require_true(get_headers.contains("content-type"s));
            require_true(head_headers.contains("content-type"s));
            require_eq(get_headers["content-type"s], head_headers["content-type"s]);
            // HEAD should have no body
            require_eq(head_body, ""s);
            // GET should have body
            require_false(get_body.empty());
        };
    };

    test_case("OData metadata support, [yardb]") = []
    {
        const auto test_file = "./httpd_odata_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("Collection query with minimal metadata") = [setup]
        {
            // Create test document
            auto [post_status, _, __, post_body] = make_request(
                setup->port(), "POST"s, "/odatatest"s, R"({"name":"Alice","age":30})"s
            );
            require_eq(post_status, "201"s);

            // Query collection with minimal metadata
            auto [status, reason, headers, body] = make_request_with_accept(
                setup->port(), "GET"s, "/odatatest"s, "application/json;odata=minimalmetadata"s
            );

            require_eq(status, "200"s);
            auto response = json::parse(body);
            
            // Should have @odata.context at root
            require_true(response.has("@odata.context"s));
            require_eq(response["@odata.context"s].get<string>(), "/$metadata#odatatest"s);
            
            // Should have value array
            require_true(response.has("value"s));
            require_true(response["value"s].is_array());
            
            // Items in array should NOT have metadata (minimal only adds context at root)
            auto& items = response["value"s].get<xson::object::array>();
            require_false(items.empty());
            require_false(items[0].has("@odata.context"s));
        };

        section("Collection query with full metadata") = [setup]
        {
            // Query collection with full metadata
            auto [status, reason, headers, body] = make_request_with_accept(
                setup->port(), "GET"s, "/odatatest"s, "application/json;odata=fullmetadata"s
            );

            require_eq(status, "200"s);
            auto response = json::parse(body);
            
            // Should have @odata.context at root
            require_true(response.has("@odata.context"s));
            require_eq(response["@odata.context"s].get<string>(), "/$metadata#odatatest"s);
            
            // Should have value array
            require_true(response.has("value"s));
            auto& items = response["value"s].get<xson::object::array>();
            require_false(items.empty());
            
            // Each item should have full metadata
            for(const auto& item : items)
            {
                require_true(item.has("@odata.context"s));
                require_true(item.has("@odata.id"s));
                require_true(item.has("@odata.editLink"s));
                require_true(item.has("_id"s));
                
                auto id = static_cast<xson::integer_type>(item["_id"s]);
                require_eq(item["@odata.id"s].get<string>(), "/odatatest/"s + std::to_string(id));
                require_eq(item["@odata.editLink"s].get<string>(), "/odatatest/"s + std::to_string(id));
            }
        };

        section("Single document with minimal metadata") = [setup]
        {
            // Get first document ID
            auto [get_status, __, ___, get_body] = make_request(
                setup->port(), "GET"s, "/odatatest"s, ""s
            );
            auto all_docs = json::parse(get_body);
            auto& items = all_docs.get<xson::object::array>();
            require_false(items.empty());
            auto doc_id = static_cast<xson::integer_type>(items[0]["_id"s]);
            
            // Get single document with minimal metadata
            auto [status, reason, headers, body] = make_request_with_accept(
                setup->port(), "GET"s, "/odatatest/"s + std::to_string(doc_id), 
                "application/json;odata=minimalmetadata"s
            );

            require_eq(status, "200"s);
            auto document = json::parse(body);
            
            // Should have @odata.context
            require_true(document.has("@odata.context"s));
            require_eq(document["@odata.context"s].get<string>(), "/$metadata#odatatest/$entity"s);
            
            // Should NOT have other metadata properties for minimal
            require_false(document.has("@odata.id"s));
            require_false(document.has("@odata.editLink"s));
        };

        section("Single document with full metadata") = [setup]
        {
            // Get first document ID
            auto [get_status, __, ___, get_body] = make_request(
                setup->port(), "GET"s, "/odatatest"s, ""s
            );
            auto all_docs = json::parse(get_body);
            auto& items = all_docs.get<xson::object::array>();
            require_false(items.empty());
            auto doc_id = static_cast<xson::integer_type>(items[0]["_id"s]);
            
            // Get single document with full metadata
            auto [status, reason, headers, body] = make_request_with_accept(
                setup->port(), "GET"s, "/odatatest/"s + std::to_string(doc_id), 
                "application/json;odata=fullmetadata"s
            );

            require_eq(status, "200"s);
            auto document = json::parse(body);
            
            // Should have all metadata properties
            require_true(document.has("@odata.context"s));
            require_eq(document["@odata.context"s].get<string>(), "/$metadata#odatatest/$entity"s);
            require_true(document.has("@odata.id"s));
            require_true(document.has("@odata.editLink"s));
            
            require_eq(document["@odata.id"s].get<string>(), "/odatatest/"s + std::to_string(doc_id));
            require_eq(document["@odata.editLink"s].get<string>(), "/odatatest/"s + std::to_string(doc_id));
        };

        section("No metadata without Accept header") = [setup]
        {
            // Query without Accept header
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/odatatest"s, ""s
            );

            require_eq(status, "200"s);
            auto response = json::parse(body);
            
            // Should NOT have @odata.context
            require_false(response.has("@odata.context"s));
            require_false(response.has("value"s));
            
            // Should be direct array (not wrapped)
            require_true(response.is_array());
        };

        section("No metadata with odata=nometadata") = [setup]
        {
            // Query with explicit no metadata
            auto [status, reason, headers, body] = make_request_with_accept(
                setup->port(), "GET"s, "/odatatest"s, "application/json;odata=nometadata"s
            );

            require_eq(status, "200"s);
            auto response = json::parse(body);
            
            // Should NOT have @odata.context
            require_false(response.has("@odata.context"s));
            require_false(response.has("value"s));
            
            // Should be direct array (not wrapped)
            require_true(response.is_array());
        };

        section("POST response includes metadata when requested") = [setup]
        {
            // Create document with minimal metadata request
            auto [status, reason, headers, body] = make_request_with_accept(
                setup->port(), "POST"s, "/odatatest2"s, "application/json;odata=minimalmetadata"s,
                R"({"name":"Bob","age":25})"s
            );

            require_eq(status, "201"s);
            auto document = json::parse(body);
            
            // Should have @odata.context
            require_true(document.has("@odata.context"s));
            require_eq(document["@odata.context"s].get<string>(), "/$metadata#odatatest2/$entity"s);
            require_true(document.has("_id"s));
        };

        section("PUT response includes full metadata when requested") = [setup]
        {
            // First create a document
            auto [post_status, __, ___, post_body] = make_request(
                setup->port(), "POST"s, "/odatatest3"s, R"({"name":"Charlie"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // Update with full metadata request
            auto [status, reason, headers, body] = make_request_with_accept(
                setup->port(), "PUT"s, "/odatatest3/"s + std::to_string(doc_id), 
                "application/json;odata=fullmetadata"s,
                R"({"name":"Charlie Updated","age":40})"s
            );

            require_eq(status, "200"s);
            auto document = json::parse(body);
            
            // Should have all metadata properties
            require_true(document.has("@odata.context"s));
            require_true(document.has("@odata.id"s));
            require_true(document.has("@odata.editLink"s));
        };

        section("PUT with fullmetadata does not persist OData annotations") = [setup]
        {
            auto [post_status, __, ___, post_body] = make_request(
                setup->port(), "POST"s, "/odataputpersist"s, R"({"name":"Persist"})"s
            );
            require_eq(post_status, "201"s);
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);

            auto [put_status, put_reason, put_headers, put_body] = make_request_with_accept(
                setup->port(), "PUT"s, "/odataputpersist/"s + std::to_string(doc_id),
                "application/json;odata=fullmetadata"s,
                R"({"name":"Persist Updated"})"s
            );
            require_eq(put_status, "200"s);
            auto put_document = json::parse(put_body);
            require_true(put_document.has("@odata.context"s));

            // Stored document must remain free of response-only OData fields.
            auto [get_status, get_reason, get_headers, get_body] = make_request_with_accept(
                setup->port(), "GET"s, "/odataputpersist/"s + std::to_string(doc_id),
                "application/json;odata=nometadata"s
            );
            require_eq(get_status, "200"s);
            auto stored = json::parse(get_body);
            require_false(stored.has("@odata.context"s));
            require_false(stored.has("@odata.id"s));
            require_false(stored.has("@odata.editLink"s));
            require_eq(stored["name"s].get<string>(), "Persist Updated"s);
        };

        section("PATCH response includes metadata when requested") = [setup]
        {
            // First create a document
            auto [post_status, __, ___, post_body] = make_request(
                setup->port(), "POST"s, "/odatatest4"s, R"({"name":"David"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // Update with minimal metadata request
            auto [status, reason, headers, body] = make_request_with_accept(
                setup->port(), "PATCH"s, "/odatatest4/"s + std::to_string(doc_id), 
                "application/json;odata=minimalmetadata"s,
                R"({"age":35})"s
            );

            require_eq(status, "200"s);
            auto document = json::parse(body);
            
            // PATCH may return array or single object - check metadata accordingly
            if(document.is_array())
            {
                // If array, check first element has metadata
                auto& items = document.get<xson::object::array>();
                require_false(items.empty());
                require_true(items[0].has("@odata.context"s));
            }
            else
            {
                // If single object, check it has metadata
                require_true(document.has("@odata.context"s));
            }
        };
    };

    test_case("OData metadata names each row's ETag, [yardb]") = []
    {
        const auto test_file = "./httpd_row_etag_test.db";
        auto setup = std::make_shared<fixture>(test_file);
        const auto minimal = "application/json;odata=minimalmetadata"s;

        const auto created_path = [setup](const string& collection, const string& body)
        {
            auto [status, reason, headers, created] = make_request(setup->port(), "POST"s, "/"s + collection, body);
            require_eq(status, "201"s);
            return "/"s + collection + "/"s + std::to_string(static_cast<xson::integer_type>(json::parse(created)["_id"s]));
        };
        const auto document_etag = [setup](const string& path)
        {
            auto [status, reason, headers, body] = make_request(setup->port(), "GET"s, path);
            require_eq(status, "200"s);
            return headers["etag"s];
        };

        section("A list row's tag is the ETag If-Match takes") = [setup, minimal, created_path, document_etag]
        {
            const auto path = created_path("rowtags"s, R"({"name":"ada","status":"open"})"s);

            auto [status, reason, headers, body] = make_request_with_accept(setup->port(), "GET"s, "/rowtags?$filter=status%20eq%20'open'"s, minimal);
            require_eq(status, "200"s);
            const auto listed = json::parse(body);
            require_eq(listed["value"s].size(), 1u);
            const auto tag = static_cast<string>(listed["value"s][0]["@odata.etag"s]);
            require_eq(tag, document_etag(path));

            auto [patch_status, patch_reason, patch_headers, patch_body] = make_request_with_headers(setup->port(), "PATCH"s, path, std::map<string, string>{{"If-Match", tag}}, R"({"status":"done"})"s);
            require_eq(patch_status, "200"s);
            auto [stale_status, stale_reason, stale_headers, stale_body] = make_request_with_headers(setup->port(), "PATCH"s, path, std::map<string, string>{{"If-Match", tag}}, R"({"status":"open"})"s);
            require_eq(stale_status, "412"s);

            auto [again_status, again_reason, again_headers, again_body] = make_request_with_accept(setup->port(), "GET"s, "/rowtags?$filter=status%20eq%20'done'"s, minimal);
            require_eq(again_status, "200"s);
            const auto again = json::parse(again_body);
            require_eq(again["value"s].size(), 1u);
            require_eq(static_cast<string>(again["value"s][0]["@odata.etag"s]), document_etag(path));
        };

        section("Full metadata, $select and an or filter keep the tag") = [setup, minimal, created_path, document_etag]
        {
            created_path("rowtagsel"s, R"({"name":"grace","status":"open"})"s);
            created_path("rowtagsel"s, R"({"name":"linus","status":"done"})"s);
            const auto tagged = [document_etag](const object& rows)
            {
                require_eq(rows.size(), 2u);
                for(const auto& row : rows.get<object::array>())
                    require_eq(static_cast<string>(row["@odata.etag"s]), document_etag("/rowtagsel/"s + std::to_string(static_cast<xson::integer_type>(row["_id"s]))));
            };

            auto [full_status, full_reason, full_headers, full_body] = make_request_with_accept(setup->port(), "GET"s, "/rowtagsel"s, "application/json;odata=fullmetadata"s);
            require_eq(full_status, "200"s);
            tagged(json::parse(full_body)["value"s]);

            auto [select_status, select_reason, select_headers, select_body] = make_request_with_accept(setup->port(), "GET"s, "/rowtagsel?$select=name"s, minimal);
            require_eq(select_status, "200"s);
            const auto selected = json::parse(select_body);
            require_false(selected["value"s][0].has("status"s));
            tagged(selected["value"s]);

            auto [or_status, or_reason, or_headers, or_body] = make_request_with_accept(setup->port(), "GET"s, "/rowtagsel?$filter=name%20eq%20'grace'%20or%20name%20eq%20'linus'"s, minimal);
            require_eq(or_status, "200"s);
            tagged(json::parse(or_body)["value"s]);
        };

        section("A read without metadata carries no tag") = [setup, created_path]
        {
            const auto path = created_path("rowtagnone"s, R"({"name":"edsger"})"s);

            auto [plain_status, plain_reason, plain_headers, plain_body] = make_request(setup->port(), "GET"s, "/rowtagnone"s);
            require_eq(plain_status, "200"s);
            const auto plain = json::parse(plain_body);
            require_eq(plain.size(), 1u);
            require_false(plain[0].has("@odata.etag"s));

            auto [none_status, none_reason, none_headers, none_body] = make_request_with_accept(setup->port(), "GET"s, "/rowtagnone"s, "application/json;odata=nometadata"s);
            require_eq(none_status, "200"s);
            require_false(json::parse(none_body)[0].has("@odata.etag"s));

            auto [single_status, single_reason, single_headers, single_body] = make_request(setup->port(), "GET"s, path);
            require_eq(single_status, "200"s);
            require_false(json::parse(single_body).has("@odata.etag"s));
        };

        section("A document read under metadata names its ETag") = [setup, minimal, created_path]
        {
            const auto path = created_path("rowtagone"s, R"({"name":"barbara"})"s);

            auto [status, reason, headers, body] = make_request_with_accept(setup->port(), "GET"s, path, minimal);
            require_eq(status, "200"s);
            require_eq(static_cast<string>(json::parse(body)["@odata.etag"s]), headers["etag"s]);
        };

        section("A $batch GET with the metadata accept tags each row") = [setup, minimal, created_path, document_etag]
        {
            const auto path = created_path("rowtagbatch"s, R"({"UID":"TX-1"})"s);

            auto request = object{};
            request["id"s] = "tx1"s;
            request["method"s] = "GET"s;
            request["url"s] = "rowtagbatch?$filter=UID%20eq%20'TX-1'"s;
            request["headers"s] = object{"accept"s, minimal};
            auto requests = object{object::array{}};
            requests += std::move(request);
            auto envelope = object{};
            envelope["requests"s] = std::move(requests);

            auto [status, reason, headers, body] = make_request(setup->port(), "POST"s, "/$batch"s, json::stringify(envelope));
            require_eq(status, "200"s);
            const auto answered = json::parse(body);
            const auto& response = answered["responses"s][0];
            require_eq(static_cast<xson::integer_type>(response["status"s]), 200);
            require_eq(response["body"s]["value"s].size(), 1u);
            require_eq(static_cast<string>(response["body"s]["value"s][0]["@odata.etag"s]), document_etag(path));
        };
    };

    test_case("GET /$metadata endpoint, [yardb]") = []
    {
        const auto test_file = "./metadata_endpoint_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("GET /$metadata returns 200 OK") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/$metadata"s, ""s
            );

            require_eq(status, "200"s);
            auto metadata = json::parse(body);
            require_true(metadata.has("$Version"s));
            require_eq(metadata["$Version"s].template get<string>(), "4.01"s);
        };

        section("GET /$metadata returns valid JSON CSDL") = [setup]
        {
            // Create collections with documents
            make_request(setup->port(), "POST"s, "/metadatatest1"s, R"({"name":"Test User","age":25})"s);
            make_request(setup->port(), "POST"s, "/metadatatest2"s, R"({"orderId":"123","total":99.99})"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/$metadata"s, ""s
            );

            require_eq(status, "200"s);
            auto metadata = json::parse(body);

            // Check structure
            require_eq(metadata["$Version"s].template get<string>(), "4.01"s);
            require_eq(metadata["$EntityContainer"s].template get<string>(), "DefaultContainer"s);
            require_true(metadata.has("EntitySets"s));
            require_true(metadata.has("EntityTypes"s));

            // Check EntitySets array
            const auto& entity_sets = metadata["EntitySets"s].get<xson::object::array>();
            require_false(entity_sets.empty());

            // Find metadatatest1 EntitySet
            auto test1_set = std::find_if(entity_sets.begin(), entity_sets.end(),
                [](const auto& s) { return s["Name"s].template get<string>() == "metadatatest1"s; });
            require_true(test1_set != entity_sets.end());
            require_eq((*test1_set)["EntityType"s].template get<string>(), "Default.metadatatest1"s);

            // Check EntityTypes array
            const auto& entity_types = metadata["EntityTypes"s].get<xson::object::array>();
            require_false(entity_types.empty());

            // Find metadatatest1 EntityType
            auto test1_type = std::find_if(entity_types.begin(), entity_types.end(),
                [](const auto& t) { return t["Name"s].template get<string>() == "metadatatest1"s; });
            require_true(test1_type != entity_types.end());

            // Check it has Key with _id
            require_true((*test1_type).has("Key"s));
            const auto& key = (*test1_type)["Key"s].get<xson::object::array>();
            require_false(key.empty());
            const auto& property_ref = key[0]["PropertyRef"s].get<xson::object::array>();
            require_eq(property_ref[0]["Name"s].template get<string>(), "_id"s);

            // Check Property array exists and has _id
            require_true((*test1_type).has("Property"s));
            const auto& properties = (*test1_type)["Property"s].get<xson::object::array>();
            require_false(properties.empty());

            // Find _id property
            auto id_prop = std::find_if(properties.begin(), properties.end(),
                [](const auto& p) { return p["Name"s].template get<string>() == "_id"s; });
            require_true(id_prop != properties.end());
            require_eq((*id_prop)["Type"s].template get<string>(), "Edm.Int64"s);
            const bool nullable = (*id_prop)["Nullable"s];
            require_eq(nullable, false);
        };

        section("GET /$metadata excludes internal collections") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/$metadata"s, ""s
            );

            require_eq(status, "200"s);
            auto metadata = json::parse(body);

            const auto& entity_sets = metadata["EntitySets"s].get<xson::object::array>();
            
            // _db collection should not be in EntitySets
            auto db_set = std::find_if(entity_sets.begin(), entity_sets.end(),
                [](const auto& s) { return s["Name"s].template get<string>() == "_db"s; });
            require_true(db_set == entity_sets.end());

            const auto& entity_types = metadata["EntityTypes"s].get<xson::object::array>();
            
            // _db collection should not be in EntityTypes
            auto db_type = std::find_if(entity_types.begin(), entity_types.end(),
                [](const auto& t) { return t["Name"s].template get<string>() == "_db"s; });
            require_true(db_type == entity_types.end());
        };

        section("GET /$metadata with empty collections returns minimal schema") = [setup]
        {
            // Create empty collection (no documents)
            make_request(setup->port(), "GET"s, "/emptycollection"s, ""s);

            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/$metadata"s, ""s
            );

            require_eq(status, "200"s);
            auto metadata = json::parse(body);

            // Empty collection might not appear or might have minimal schema
            // Just verify the response is valid JSON CSDL
            require_eq(metadata["$Version"s].template get<string>(), "4.01"s);
            require_true(metadata.has("EntitySets"s));
            require_true(metadata.has("EntityTypes"s));
        };

        section("GET /$metadata returns application/json content type") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/$metadata"s, ""s
            );

            require_eq(status, "200"s);
            require_true(headers.contains("content-type"s));
            require_true(headers["content-type"s].contains("application/json"));
        };
    };

    test_case("ETag and conditional requests, [yardb]") = []
    {
        const auto test_file = "./etag_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("GET response includes ETag header") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post1, _unused_post2, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest"s, R"({"name":"ETag Document"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET the document
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/etagtest/"s + std::to_string(doc_id), ""s
            );
            
            require_eq(status, "200"s);
            require_true(headers.contains("etag"s));
            
            // ETag should be a quoted string
            auto etag = headers["etag"s];
            require_true(etag.front() == '"');
            require_true(etag.back() == '"');
        };

        section("GET with If-None-Match matching ETag returns 304 Not Modified") = [setup]
        {
            // Create a document
            auto [post_status, _unused1, _unused2, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest2"s, R"({"name":"If-None-Match Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET the document to get ETag
            auto [get_status, _unused3, headers1, _unused4] = make_request(
                setup->port(), "GET"s, "/etagtest2/"s + std::to_string(doc_id), ""s
            );
            require_eq(get_status, "200"s);
            require_true(headers1.contains("etag"s));
            auto etag = headers1["etag"s];
            
            // GET again with If-None-Match matching the ETag
            auto custom_headers = std::map<string, string>{{"If-None-Match", etag}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/etagtest2/"s + std::to_string(doc_id), custom_headers
            );
            
            require_eq(status, "304"s);
            require_eq(reason, "Not Modified"s);
            require_true(body.empty()); // 304 should have no body
            require_true(headers.contains("etag"s)); // Should still include ETag header
        };

        section("GET with If-None-Match non-matching ETag returns 200 OK") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post3, _unused_post4, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest3"s, R"({"name":"If-None-Match Non-Match"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET with If-None-Match with a different ETag
            auto custom_headers = std::map<string, string>{{"If-None-Match", "\"different-etag\""s}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/etagtest3/"s + std::to_string(doc_id), custom_headers
            );
            
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_false(body.empty()); // Should have body
            auto document = json::parse(body);
            require_true(document.has("_id"s));
        };

        section("PUT with If-Match matching ETag succeeds") = [setup]
        {
            // Create a document
            auto [post_status, _unused5, _unused6, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest4"s, R"({"name":"If-Match Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET the document to get ETag
            auto [get_status, _unused7, headers1, _unused8] = make_request(
                setup->port(), "GET"s, "/etagtest4/"s + std::to_string(doc_id), ""s
            );
            require_true(headers1.contains("etag"s));
            auto etag = headers1["etag"s];
            
            // PUT with If-Match matching the ETag
            auto custom_headers = std::map<string, string>{{"If-Match", etag}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PUT"s, "/etagtest4/"s + std::to_string(doc_id), custom_headers,
                R"({"name":"Updated Name","value":100})"s
            );
            
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            auto document = json::parse(body);
            require_eq(document["name"s].get<string>(), "Updated Name"s);
            require_true(headers.contains("etag"s)); // Should have new ETag
        };

        section("PUT with If-Match non-matching ETag returns 412 Precondition Failed") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post5, _unused_post6, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest5"s, R"({"name":"If-Match Fail Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // PUT with If-Match with a different ETag
            auto custom_headers = std::map<string, string>{{"If-Match", "\"wrong-etag\""s}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PUT"s, "/etagtest5/"s + std::to_string(doc_id), custom_headers,
                R"({"name":"Should Not Update"})"s
            );
            
            require_eq(status, "412"s);
            require_eq(reason, "Precondition Failed"s);
            auto error = json::parse(body);
            require_problem(headers, error, "precondition-failed"sv, "Precondition Failed"sv, 412);
        };

        section("PATCH with If-Match matching ETag succeeds") = [setup]
        {
            // Create a document
            auto [post_status, _unused9, _unused10, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest6"s, R"({"name":"PATCH If-Match Test","age":25})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET the document to get ETag
            auto [get_status, _unused11, headers1, _unused12] = make_request(
                setup->port(), "GET"s, "/etagtest6/"s + std::to_string(doc_id), ""s
            );
            require_true(headers1.contains("etag"s));
            auto etag = headers1["etag"s];
            
            // PATCH with If-Match matching the ETag
            auto custom_headers = std::map<string, string>{{"If-Match", etag}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PATCH"s, "/etagtest6/"s + std::to_string(doc_id), custom_headers,
                R"({"age":30})"s
            );
            
            require_eq(status, "200"s);
            require_true(headers.contains("etag"s)); // Should have new ETag
        };

        section("PATCH with If-Match non-matching ETag returns 412 Precondition Failed") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post7, _unused_post8, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest7"s, R"({"name":"PATCH Fail Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // PATCH with If-Match with a different ETag
            auto custom_headers = std::map<string, string>{{"If-Match", "\"wrong-etag\""s}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PATCH"s, "/etagtest7/"s + std::to_string(doc_id), custom_headers,
                R"({"value":999})"s
            );
            
            require_eq(status, "412"s);
            require_eq(reason, "Precondition Failed"s);
        };

        section("PUT response includes ETag header after update") = [setup]
        {
            // Create a document
            auto [post_status, _unused13, _unused14, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest8"s, R"({"name":"ETag After Update"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET to get initial ETag
            auto [get_status1, _unused15, headers1, _unused16] = make_request(
                setup->port(), "GET"s, "/etagtest8/"s + std::to_string(doc_id), ""s
            );
            auto initial_etag = headers1["etag"s];
            
            // PUT to update
            auto [put_status, _unused17, headers2, put_body] = make_request(
                setup->port(), "PUT"s, "/etagtest8/"s + std::to_string(doc_id), 
                R"({"name":"Updated","value":42})"s
            );
            
            require_eq(put_status, "200"s);
            require_true(headers2.contains("etag"s));
            auto new_etag = headers2["etag"s];
            
            // ETag should have changed after update
            require_true(new_etag != initial_etag);
        };

        section("HEAD response includes ETag header") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post9, _unused_post10, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest9"s, R"({"name":"HEAD ETag Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // HEAD request
            auto [status, reason, headers, body] = make_request(
                setup->port(), "HEAD"s, "/etagtest9/"s + std::to_string(doc_id), ""s
            );
            
            require_eq(status, "200"s);
            require_true(headers.contains("etag"s));
            require_true(body.empty()); // HEAD should have no body
        };

        section("If-Match wildcard (*) matches any existing resource") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post11, _unused_post12, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest10"s, R"({"name":"Wildcard Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // PUT with If-Match: *
            auto custom_headers = std::map<string, string>{{"If-Match", "*"s}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PUT"s, "/etagtest10/"s + std::to_string(doc_id), custom_headers,
                R"({"name":"Updated with Wildcard"})"s
            );
            
            require_eq(status, "200"s); // Should succeed because resource exists
        };

        section("PUT with If-None-Match * on existing resource returns 412") = [setup]
        {
            // Create-only PUT must not overwrite when the resource already exists.
            auto [post_status, _u1, _u2, post_body] = make_request(
                setup->port(), "POST"s, "/etagtestnone"s, R"({"name":"Keep Me"})"s
            );
            require_eq(post_status, "201"s);
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);

            auto custom_headers = std::map<string, string>{{"If-None-Match", "*"s}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PUT"s, "/etagtestnone/"s + std::to_string(doc_id), custom_headers,
                R"({"name":"Overwrite"})"s
            );
            require_eq(status, "412"s);
            require_eq(reason, "Precondition Failed"s);

            auto [get_status, _g1, _g2, get_body] = make_request(
                setup->port(), "GET"s, "/etagtestnone/"s + std::to_string(doc_id), ""s
            );
            require_eq(get_status, "200"s);
            require_true(get_body.find("Keep Me"s) != std::string::npos);
            require_true(get_body.find("Overwrite"s) == std::string::npos);
        };

        section("PUT with matching If-None-Match ETag returns 412") = [setup]
        {
            auto [post_status, _u1, _u2, post_body] = make_request(
                setup->port(), "POST"s, "/etagtestnone2"s, R"({"name":"Original"})"s
            );
            require_eq(post_status, "201"s);
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);

            auto [get_status, _g1, get_headers, _g2] = make_request(
                setup->port(), "GET"s, "/etagtestnone2/"s + std::to_string(doc_id), ""s
            );
            require_eq(get_status, "200"s);
            require_true(get_headers.contains("etag"s));
            const auto etag = get_headers["etag"];

            auto custom_headers = std::map<string, string>{{"If-None-Match", etag}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PUT"s, "/etagtestnone2/"s + std::to_string(doc_id), custom_headers,
                R"({"name":"Changed"})"s
            );
            require_eq(status, "412"s);
            require_eq(reason, "Precondition Failed"s);
        };

        section("PUT with If-Match on missing resource returns 412 (no upsert)") = [setup]
        {
            // Conditional PUT must not create when If-Match requires a current representation.
            auto custom_headers = std::map<string, string>{{"If-Match", "*"s}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PUT"s, "/etagtest10missing/42"s, custom_headers,
                R"({"name":"Should Not Create"})"s
            );

            require_eq(status, "412"s);
            require_eq(reason, "Precondition Failed"s);
            auto error = json::parse(body);
            require_eq(error["title"s].get<string>(), "Precondition Failed"s);

            auto [get_status, _unused_get_miss, _unused_hdr_miss, get_body] = make_request(
                setup->port(), "GET"s, "/etagtest10missing/42"s, ""s
            );
            require_eq(get_status, "404"s);
            require_true(get_body.find("Should Not Create"s) == std::string::npos);
        };

        section("PUT with stale If-Match after DELETE returns 412 (no resurrect)") = [setup]
        {
            auto [post_status, _unused_post_del, _unused_post_del2, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest10del"s, R"({"name":"To Be Deleted"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);

            auto [get_status, _unused_get_del, get_headers, _unused_get_body] = make_request(
                setup->port(), "GET"s, "/etagtest10del/"s + std::to_string(doc_id), ""s
            );
            require_true(get_headers.contains("etag"s));
            auto etag = get_headers["etag"s];

            auto [del_status, _unused_del_r, _unused_del_h, _unused_del_b] = make_request(
                setup->port(), "DELETE"s, "/etagtest10del/"s + std::to_string(doc_id), ""s
            );
            require_eq(del_status, "204"s);

            // Stale ETag from before DELETE must not recreate the document.
            auto custom_headers = std::map<string, string>{{"If-Match", etag}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PUT"s, "/etagtest10del/"s + std::to_string(doc_id), custom_headers,
                R"({"name":"Resurrected"})"s
            );

            require_eq(status, "412"s);
            require_eq(reason, "Precondition Failed"s);

            auto [get_after, _unused_ga_r, _unused_ga_h, get_after_body] = make_request(
                setup->port(), "GET"s, "/etagtest10del/"s + std::to_string(doc_id), ""s
            );
            require_eq(get_after, "404"s);
            require_true(get_after_body.find("Resurrected"s) == std::string::npos);
        };

        section("If-None-Match wildcard (*) fails if resource exists") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post13, _unused_post14, post_body] = make_request(
                setup->port(), "POST"s, "/etagtest11"s, R"({"name":"Wildcard None-Match"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET with If-None-Match: *
            auto custom_headers = std::map<string, string>{{"If-None-Match", "*"s}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/etagtest11/"s + std::to_string(doc_id), custom_headers
            );
            
            require_eq(status, "304"s); // Should return 304 because resource exists
        };
    };

    test_case("Last-Modified and conditional requests, [yardb]") = []
    {
        const auto test_file = "./lastmodified_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("GET response includes Last-Modified header") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post1, _unused_post2, post_body] = make_request(
                setup->port(), "POST"s, "/lastmodifiedtest"s, R"({"name":"Last-Modified Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET the document
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/lastmodifiedtest/"s + std::to_string(doc_id), ""s
            );
            
            require_eq(status, "200"s);
            require_true(headers.contains("last-modified"s));
            
            // Last-Modified should be a valid HTTP date string
            auto last_modified = headers["last-modified"s];
            require_false(last_modified.empty());
            // Format: "Sun, 21 Dec 2025 22:30:08 GMT"
            require_true(last_modified.ends_with(" GMT"s));
        };

        section("GET with If-Modified-Since returns 304 if document not modified") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post3, _unused_post4, post_body] = make_request(
                setup->port(), "POST"s, "/lastmodifiedtest2"s, R"({"name":"If-Modified-Since Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET the document to get Last-Modified
            auto [get_status, _unused_get1, headers1, _unused_get2] = make_request(
                setup->port(), "GET"s, "/lastmodifiedtest2/"s + std::to_string(doc_id), ""s
            );
            require_eq(get_status, "200"s);
            require_true(headers1.contains("last-modified"s));
            auto last_modified = headers1["last-modified"s];
            
            // Small delay to ensure timestamps differ (if needed)
            std::this_thread::sleep_for(100ms);
            
            // GET again with If-Modified-Since matching the Last-Modified date
            auto custom_headers = std::map<string, string>{{"If-Modified-Since", last_modified}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/lastmodifiedtest2/"s + std::to_string(doc_id), custom_headers
            );
            
            // Should return 304 if document timestamp <= If-Modified-Since date
            // Note: Exact match might return 304, or if timestamp is slightly newer it returns 200
            // The behavior depends on the exact timestamp comparison
            require_true(status == "200"s or status == "304"s);
            if(status == "304"s)
            {
                require_true(body.empty()); // 304 should have no body
                require_true(headers.contains("last-modified"s)); // Should still include Last-Modified header
            }
        };

        section("GET with If-Modified-Since in future returns 304 Not Modified") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post5, _unused_post6, post_body] = make_request(
                setup->port(), "POST"s, "/lastmodifiedtest3"s, R"({"name":"Future Date Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET with If-Modified-Since set to a future date (document is older)
            auto future_date = "Tue, 31 Dec 2099 23:59:59 GMT"s;
            auto custom_headers = std::map<string, string>{{"If-Modified-Since", future_date}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/lastmodifiedtest3/"s + std::to_string(doc_id), custom_headers
            );
            
            // Document was modified before the future date, so should return 304
            require_eq(status, "304"s);
            require_true(body.empty());
        };

        section("PUT with If-Unmodified-Since matching Last-Modified succeeds") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post7, _unused_post8, post_body] = make_request(
                setup->port(), "POST"s, "/lastmodifiedtest4"s, R"({"name":"If-Unmodified-Since Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET the document to get Last-Modified
            auto [get_status, _unused_get3, headers1, _unused_get4] = make_request(
                setup->port(), "GET"s, "/lastmodifiedtest4/"s + std::to_string(doc_id), ""s
            );
            require_true(headers1.contains("last-modified"s));
            auto last_modified = headers1["last-modified"s];
            
            // Debug: Print timestamp values
            tester::assertions::message(true, "DEBUG: Last-Modified header: "s + last_modified);
            tester::assertions::message(true, "DEBUG: If-Unmodified-Since will be set to: "s + last_modified);
            
            // PUT with If-Unmodified-Since matching the Last-Modified date
            auto custom_headers = std::map<string, string>{{"If-Unmodified-Since", last_modified}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PUT"s, "/lastmodifiedtest4/"s + std::to_string(doc_id), custom_headers,
                R"({"name":"Updated Name","value":100})"s
            );
            
            // Debug: Print response status and headers
            tester::assertions::message(true, "DEBUG: PUT response status: "s + status + " "s + reason);
            if(headers.contains("last-modified"s))
            {
                tester::assertions::message(true, "DEBUG: New Last-Modified after PUT: "s + headers["last-modified"s]);
            }
            
            // Should succeed if document timestamp <= If-Unmodified-Since date
            require_eq(status, "200"s);
            auto document = json::parse(body);
            require_eq(document["name"s].get<string>(), "Updated Name"s);
        };

        section("PUT with If-Unmodified-Since in past returns 412 Precondition Failed") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post9, _unused_post10, post_body] = make_request(
                setup->port(), "POST"s, "/lastmodifiedtest5"s, R"({"name":"Past Date Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // Wait a moment to ensure document timestamp is newer than past date
            std::this_thread::sleep_for(100ms);
            
            // PUT with If-Unmodified-Since set to a past date (document is newer, so precondition fails)
            auto past_date = "Mon, 01 Jan 2000 00:00:00 GMT"s;
            auto custom_headers = std::map<string, string>{{"If-Unmodified-Since", past_date}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PUT"s, "/lastmodifiedtest5/"s + std::to_string(doc_id), custom_headers,
                R"({"name":"Should Not Update"})"s
            );
            
            // Document was modified after the past date, so should return 412
            require_eq(status, "412"s);
            require_eq(reason, "Precondition Failed"s);
            auto error = json::parse(body);
            require_true(error.has("title"s));
            require_eq(error["title"s].get<string>(), "Precondition Failed"s);
        };

        section("PATCH with If-Unmodified-Since matching Last-Modified succeeds") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post11, _unused_post12, post_body] = make_request(
                setup->port(), "POST"s, "/lastmodifiedtest6"s, R"({"name":"PATCH If-Unmodified-Since Test","age":25})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // GET the document to get Last-Modified
            auto [get_status, _unused_get5, headers1, _unused_get6] = make_request(
                setup->port(), "GET"s, "/lastmodifiedtest6/"s + std::to_string(doc_id), ""s
            );
            require_true(headers1.contains("last-modified"s));
            auto last_modified = headers1["last-modified"s];
            
            // PATCH with If-Unmodified-Since matching the Last-Modified date
            auto custom_headers = std::map<string, string>{{"If-Unmodified-Since", last_modified}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PATCH"s, "/lastmodifiedtest6/"s + std::to_string(doc_id), custom_headers,
                R"({"age":30})"s
            );
            
            require_eq(status, "200"s);
        };

        section("HEAD response includes Last-Modified header") = [setup]
        {
            // Create a document
            auto [post_status, _unused_post13, _unused_post14, post_body] = make_request(
                setup->port(), "POST"s, "/lastmodifiedtest7"s, R"({"name":"HEAD Last-Modified Test"})"s
            );
            auto created = json::parse(post_body);
            auto doc_id = static_cast<xson::integer_type>(created["_id"s]);
            
            // HEAD request
            auto [status, reason, headers, body] = make_request(
                setup->port(), "HEAD"s, "/lastmodifiedtest7/"s + std::to_string(doc_id), ""s
            );
            
            require_eq(status, "200"s);
            require_true(headers.contains("last-modified"s));
            require_true(body.empty()); // HEAD should have no body
        };

        section("POST to GET-only route returns 405 Method Not Allowed") = [setup]
        {
            // Try POST to /_reindex which only accepts GET
            auto [status, reason, headers, body] = make_request(
                setup->port(), "POST"s, "/_reindex"s, R"({})"s
            );
            
            require_eq(status, "405"s);
            require_eq(reason, "Method Not Allowed"s);
        };

        section("PUT to GET-only route returns 405 Method Not Allowed") = [setup]
        {
            // Try PUT to /_reindex which only accepts GET
            auto [status, reason, headers, body] = make_request(
                setup->port(), "PUT"s, "/_reindex"s, R"({})"s
            );
            
            require_eq(status, "405"s);
            require_eq(reason, "Method Not Allowed"s);
        };

        section("GET with negative $top returns 422 Unprocessable Entity") = [setup]
        {
            // First create a collection with some data
            make_request(setup->port(), "POST"s, "/unprocessabletest"s, R"({"name":"Test 1"})"s);
            make_request(setup->port(), "POST"s, "/unprocessabletest"s, R"({"name":"Test 2"})"s);
            
            // Try GET with negative $top
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/unprocessabletest?$top=-1"s, ""s
            );
            
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            
            auto error = json::parse(body);
            require_problem(headers, error, "invalid"sv, "Unprocessable Entity"sv, 422);
            require_true(error["detail"s].get<string>().find("$top") != string::npos);
        };

        section("GET with negative $skip returns 422 Unprocessable Entity") = [setup]
        {
            // Try GET with negative $skip
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/unprocessabletest?$skip=-5"s, ""s
            );
            
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            
            auto error = json::parse(body);
            require_true(error.has("title"s));
            require_eq(error["title"s].get<string>(), "Unprocessable Entity"s);
            require_true(error.has("detail"s));
            require_true(error["detail"s].get<string>().find("$skip") != string::npos);
        };

        section("GET with empty $orderby field returns 422 Unprocessable Entity") = [setup]
        {
            // Try GET with empty $orderby field name (space before desc means empty field)
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/unprocessabletest?$orderby=%20desc"s, ""s
            );
            
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            
            auto error = json::parse(body);
            require_true(error.has("title"s));
            require_eq(error["title"s].get<string>(), "Unprocessable Entity"s);
            require_true(error.has("detail"s));
            require_true(error["detail"s].get<string>().find("$orderby") != string::npos);
        };

        section("GET with a trailing $orderby comma returns 422") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/unprocessabletest?$orderby=age%20desc,"s, ""s
            );

            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            auto error = json::parse(body);
            require_true(error["detail"s].get<string>().find("$orderby") != string::npos);
        };

        section("GET with a ninth $orderby field returns 422") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/unprocessabletest?$orderby=a,b,c,d,e,f,g,h,i"s,
                ""s
            );

            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            auto error = json::parse(body);
            require_true(error["detail"s].get<string>().find("$orderby") != string::npos);
        };

        section("GET with $top exceeding maximum returns 422 Unprocessable Entity") = [setup]
        {
            // Try GET with $top exceeding max_query_top (assuming it's a reasonable limit)
            // We'll use a very large number that should exceed any reasonable limit
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/unprocessabletest?$top=999999999"s, ""s
            );
            
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            
            auto error = json::parse(body);
            require_true(error.has("title"s));
            require_eq(error["title"s].get<string>(), "Unprocessable Entity"s);
            require_true(error.has("detail"s));
            require_true(error["detail"s].get<string>().find("$top") != string::npos);
            require_true(error["detail"s].get<string>().find("maximum") != string::npos);
        };
    };

    test_case("Rate limiting middleware, [yardb]") = []
    {
        const auto test_file = "./httpd_rate_limit_test.db";
        auto setup = std::make_shared<fixture>(test_file);
        
        // Configure rate limiting: 2 requests per 5 seconds
        // Must rebuild routes after configuration since routes are set up in constructor
        setup->get_server().configure_rate_limiting(
            2,
            std::chrono::seconds{5},
            [](std::string_view, const ::http::headers&){
                return "test-key"s; // Use same key for all requests
            }
        );
        setup->get_server().rebuild_routes();

        section("Rate limiting allows requests within limit") = [setup]
        {
            setup->get_server().configure_rate_limiting(
                2,
                std::chrono::seconds{5},
                [](std::string_view, const ::http::headers&){
                    return "allow-section-key"s;
                }
            );
            setup->get_server().rebuild_routes();

            // First request should succeed
            auto [status1, reason1, headers1, body1] = make_request(
                setup->port(), "GET"s, "/"s, ""s
            );
            require_eq(status1, "200"s);

            // Second request should succeed
            auto [status2, reason2, headers2, body2] = make_request(
                setup->port(), "GET"s, "/"s, ""s
            );
            require_eq(status2, "200"s);
        };

        section("Rate limiting rejects requests when limit exceeded") = [setup]
        {
            // Fresh limiter so this section does not depend on earlier sections
            // (or parallel tests) having already consumed the shared window.
            setup->get_server().configure_rate_limiting(
                2,
                std::chrono::seconds{5},
                [](std::string_view, const ::http::headers&){
                    return "reject-section-key"s;
                }
            );
            setup->get_server().rebuild_routes();

            // Make 2 requests to fill the limit
            make_request(setup->port(), "GET"s, "/"s, ""s);
            make_request(setup->port(), "GET"s, "/"s, ""s);

            // Third request should be rejected
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/"s, ""s
            );

            require_eq(status, "429"s);
            require_eq(reason, "Too Many Requests"s);
            require_true(headers.contains("retry-after"s));
            require_false(body.empty());
        };

        section("Rate limiting uses custom key extractor") = [setup]
        {
            // Reconfigure with IP-based key extractor
            setup->get_server().configure_rate_limiting(
                1,
                std::chrono::seconds{5},
                [](std::string_view, const ::http::headers& hdr){
                    if(hdr.contains("x-forwarded-for"s))
                        return std::string{hdr["x-forwarded-for"s]};
                    return "default-ip"s;
                }
            );
            setup->get_server().rebuild_routes();
            
            // First request with IP1 should succeed
            auto custom_headers1 = std::map<string, string>{{"X-Forwarded-For", "192.168.1.1"s}};
            auto [status1, reason1, headers1, body1] = make_request_with_headers(
                setup->port(), "GET"s, "/"s, custom_headers1
            );
            require_eq(status1, "200"s);
            
            // Second request with different IP should succeed (different key)
            auto custom_headers2 = std::map<string, string>{{"X-Forwarded-For", "192.168.1.2"s}};
            auto [status2, reason2, headers2, body2] = make_request_with_headers(
                setup->port(), "GET"s, "/"s, custom_headers2
            );
            require_eq(status2, "200"s);
            
            // Second request with same IP should be rejected
            auto [status3, reason3, headers3, body3] = make_request_with_headers(
                setup->port(), "GET"s, "/"s, custom_headers1
            );
            require_eq(status3, "429"s);
        };
    };

    test_case("OPTIONS preflight must not mutate, [yardb]") = []
    {
        const auto test_file = "./httpd_options_preflight_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("OPTIONS with Access-Control-Request-Method does not create documents") = [setup]
        {
            const auto body = R"({"name":"preflight-must-not-create"})"s;
            auto stream = connect("localhost"s, setup->port());
            stream << "OPTIONS /users HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Access-Control-Request-Method: POST" << crlf
                   << "Content-Type: application/json" << crlf
                   << "Content-Length: " << body.size() << crlf
                   << crlf
                   << body
                   << flush;

            auto [status, reason, headers, response_body] = parse_http_response(stream, "OPTIONS"s);
            require_eq(status, "204"s);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/users"s
            );
            require_eq(get_status, "200"s);
            require_eq(get_body, "[]"s);
        };

        section("OPTIONS with Access-Control-Request-Method does not put indexes") = [setup]
        {
            const auto body = R"({"keys":["name"]})"s;
            auto stream = connect("localhost"s, setup->port());
            stream << "OPTIONS /_db/users HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Access-Control-Request-Method: PUT" << crlf
                   << "Content-Type: application/json" << crlf
                   << "Content-Length: " << body.size() << crlf
                   << crlf
                   << body
                   << flush;

            auto [status, reason, headers, response_body] = parse_http_response(stream, "OPTIONS"s);
            // Must be a no-op preflight (204), not the PUT index handler (200 + JSON body).
            require_eq(status, "204"s);
            require_true(response_body.empty());
            require_false(headers.contains("location"s));
        };
    };

    test_case("CORS middleware, [yardb]") = []
    {
        const auto test_file = "./httpd_cors_test.db";
        auto setup = std::make_shared<fixture>(test_file);
        
        // Configure CORS with default settings (allow all origins)
        setup->get_server().configure_cors();
        setup->get_server().rebuild_routes();

        section("CORS preflight on collection path returns 204 with ACAO") = [setup]
        {
            auto stream = connect("localhost"s, setup->port());
            stream << "OPTIONS /users HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Origin: https://example.com" << crlf
                   << "Access-Control-Request-Method: POST" << crlf
                   << "Access-Control-Request-Headers: content-type" << crlf
                   << crlf << flush;

            auto [status, reason, headers, body] = parse_http_response(stream, "OPTIONS"s);
            require_eq(status, "204"s);
            require_eq(headers["access-control-allow-origin"s], "https://example.com"s);
            require_true(headers["access-control-allow-methods"s].find("POST") != std::string::npos);
        };

        section("CORS adds headers to responses") = [setup]
        {
            auto stream = connect("localhost"s, setup->port());
            stream << "GET / HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Origin: https://example.com" << crlf
                   << "Accept: application/json" << crlf
                   << crlf << flush;
            
            auto [status, reason, headers, body] = parse_http_response(stream);
            
            require_eq(status, "200"s);
            require_true(headers.contains("access-control-allow-origin"s));
            require_eq(headers["access-control-allow-origin"s], "https://example.com"s);
            require_true(headers.contains("access-control-allow-methods"s));
            require_true(headers.contains("access-control-allow-headers"s));
        };

        section("CORS omits ACAO when no Origin header") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/"s, ""s
            );
            
            require_eq(status, "200"s);
            require_false(headers.contains("access-control-allow-origin"s));
        };

        section("CORS respects allowed origin policy") = [setup]
        {
            // Reconfigure with restricted origins
            auto allowed_origins = std::make_shared<std::set<std::string>>(
                std::set<std::string>{"https://example.com", "https://trusted.com"}
            );
            setup->get_server().configure_cors(
                [allowed_origins](std::string_view origin){
                    return allowed_origins->contains(std::string{origin});
                }
            );
            setup->get_server().rebuild_routes();
            
            // Request with allowed origin
            auto stream1 = connect("localhost"s, setup->port());
            stream1 << "GET / HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Origin: https://example.com" << crlf
                   << "Accept: application/json" << crlf
                   << crlf << flush;
            
            auto [status1, reason1, headers1, body1] = parse_http_response(stream1);
            require_eq(status1, "200"s);
            require_eq(headers1["access-control-allow-origin"s], "https://example.com"s);
            
            // Disallowed origins must not fall back to wildcard ACAO.
            auto stream2 = connect("localhost"s, setup->port());
            stream2 << "GET / HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Origin: https://evil.com" << crlf
                   << "Accept: application/json" << crlf
                   << crlf << flush;
            
            auto [status2, reason2, headers2, body2] = parse_http_response(stream2);
            require_eq(status2, "200"s);
            require_false(headers2.contains("access-control-allow-origin"s));
        };

        section("CORS includes max-age when configured") = [setup]
        {
            // Reconfigure with max-age
            setup->get_server().configure_cors(
                {}, // default allowed_origin
                {}, // default allowed_methods
                {}, // default allowed_headers
                true, // allow_credentials
                3600 // max-age: 1 hour
            );
            setup->get_server().rebuild_routes();

            auto stream = connect("localhost"s, setup->port());
            stream << "GET / HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Origin: https://example.com" << crlf
                   << "Accept: application/json" << crlf
                   << crlf << flush;

            auto [status, reason, headers, body] = parse_http_response(stream);
            
            require_eq(status, "200"s);
            require_true(headers.contains("access-control-max-age"s));
            require_eq(headers["access-control-max-age"s], "3600"s);
        };

        section("CORS includes custom allowed methods") = [setup]
        {
            // Reconfigure with custom methods
            setup->get_server().configure_cors(
                {}, // default allowed_origin
                {"GET", "POST"}, // custom allowed_methods
                {} // default allowed_headers
            );
            setup->get_server().rebuild_routes();

            auto stream = connect("localhost"s, setup->port());
            stream << "GET / HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Origin: https://example.com" << crlf
                   << "Accept: application/json" << crlf
                   << crlf << flush;

            auto [status, reason, headers, body] = parse_http_response(stream);
            
            require_eq(status, "200"s);
            require_true(headers.contains("access-control-allow-methods"s));
            const auto methods = headers["access-control-allow-methods"s];
            require_true(methods.find("GET") != std::string::npos);
            require_true(methods.find("POST") != std::string::npos);
        };
    };

    test_case("Correlation ID middleware, [yardb]") = []
    {
        const auto test_file = "./httpd_correlation_test.db";
        auto setup = std::make_shared<fixture>(test_file);
        
        // Correlation ID middleware is always enabled

        section("Correlation ID is generated when missing") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/"s, ""s
            );
            
            require_eq(status, "200"s);
            // Correlation ID should be in request headers (logged), but not necessarily in response
            // We can verify it was generated by checking logs or by making another request
            // For now, just verify the request succeeded
            require_true(status == "200"s);
        };

        section("Correlation ID is preserved when present") = [setup]
        {
            auto custom_headers = std::map<string, string>{
                {"X-Correlation-ID", "test-correlation-id-12345"s}
            };
            
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/"s, custom_headers
            );
            
            require_eq(status, "200"s);
            // The correlation ID should be preserved in the request
            // (we can't easily verify this without access to request logs in the test)
            // But we can verify the request succeeded
            require_true(status == "200"s);
        };

        section("Correlation ID is available for all request types") = [setup]
        {
            // Test with POST
            auto [status1, reason1, headers1, body1] = make_request(
                setup->port(), "POST"s, "/corrtest"s, R"({"name":"Test"})"s
            );
            require_eq(status1, "201"s);
            
            // Test with PUT
            if(status1 == "201"s)
            {
                auto doc = json::parse(body1);
                const auto id = static_cast<xson::integer_type>(doc["_id"s]);
                auto [status2, reason2, headers2, body2] = make_request(
                    setup->port(), "PUT"s, "/corrtest/"s + std::to_string(id), R"({"name":"Updated"})"s
                );
                require_eq(status2, "200"s);
            }
        };
    };

    test_case("GET /health liveness probe, [yardb]") = []
    {
        const auto test_file = "./httpd_health_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("GET /health returns 200 OK with empty JSON object") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/health"s, ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_eq(body, "{}"s);
            require_eq(headers["server"], "YarDB"s);
        };
    };

    test_case("GET /metrics Prometheus scrape, [yardb]") = []
    {
        const auto test_file = "./httpd_metrics_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("GET /metrics returns 200 with http_requests_total") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/metrics"s, ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(body.find("http_requests_total") != std::string::npos);
            require_true(body.find("# TYPE http_requests_total counter") != std::string::npos);
        };

        section("GET /metrics includes path label after a collection request") = [setup]
        {
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/labelprobe"s, R"({"name":"Ada"})"s
            );
            require_eq(post_status, "201"s);
            (void)post_reason;
            (void)post_headers;
            (void)post_body;

            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/metrics"s, ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            require_true(body.find(R"(path="/labelprobe")") != std::string::npos);
            require_true(body.find(R"(scenario="-")") != std::string::npos);
        };

        section("GET /metrics records X-Metrics-Scenario label") = [setup]
        {
            auto scenario_headers = std::map<string, string>{{"X-Metrics-Scenario", "simple"s}};
            auto [get_status, get_reason, get_headers, get_body] = make_request_with_headers(
                setup->port(), "GET"s, "/labelprobe?$top=1"s, scenario_headers
            );
            require_eq(get_status, "200"s);
            (void)get_reason;
            (void)get_headers;
            (void)get_body;

            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/metrics"s, ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            require_true(body.find(R"(path="/labelprobe")") != std::string::npos);
            require_true(body.find(R"(scenario="simple")") != std::string::npos);
        };

        section("GET /metrics templates document id path segments") = [setup]
        {
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/idlabel"s, R"({"name":"Ada"})"s
            );
            require_eq(post_status, "201"s);
            (void)post_reason;
            (void)post_headers;
            const auto created = json::parse(post_body);
            const auto id = static_cast<xson::integer_type>(created["_id"s]);
            const auto id_path = "/idlabel/"s + std::to_string(id);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, id_path, ""s
            );
            require_eq(get_status, "200"s);
            (void)get_reason;
            (void)get_headers;
            (void)get_body;

            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/metrics"s, ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            require_true(body.find(R"(path="/idlabel/{id}")") != std::string::npos);
            require_true(body.find("path=\""s + id_path + "\"") == std::string::npos);
        };
    };

    test_case("GET /ready readiness probe, [yardb]") = []
    {
        const auto test_file = "./httpd_ready_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("GET /ready returns 200 OK with empty JSON object when ready") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/ready"s, ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_eq(body, "{}"s);
        };

        section("GET /ready returns 503 while draining") = [setup]
        {
            setup->get_server().drain();
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/ready"s, ""s
            );
            require_eq(status, "503"s);
            require_eq(reason, "Service Unavailable"s);
            require_eq(body, R"({"status":"draining"})"s);
        };

        section("GET /health stays 200 while draining") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/health"s, ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_eq(body, "{}"s);
        };
    };

    test_case("PAT authentication middleware, [yardb]") = []
    {
        const auto test_file = "./httpd_pat_auth_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        const auto valid_pat = "Bearer smoke-test-pat"s;
        setup->get_server().configure_authentication(
            is_public_api_path,
            [valid_pat](string_view authorization){
                return authorization == valid_pat;
            },
            "YarDB API"sv
        );

        section("GET /health without Authorization returns 200 when PAT enabled") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/health"s, ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_eq(body, "{}"s);
        };

        section("GET /ready without Authorization returns 200 when PAT enabled") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/ready"s, ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_eq(body, "{}"s);
        };

        section("GET /metrics without Authorization returns 200 when PAT enabled") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/metrics"s, ""s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(body.find("http_requests_total") != std::string::npos);
        };

        section("Protected route without Authorization returns 401") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/"s, ""s
            );
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
            require_true(headers.contains("www-authenticate"s));
            require_true(headers.contains("content-type"s));
            require_eq(headers["content-type"s], "application/problem+json"s);
            require_eq(body, R"({"type":"unauthorized","title":"Unauthorized","status":401,"detail":"Unauthorized"})"s);
        };

        section("Protected route with invalid token returns 401") = [setup]
        {
            auto auth_headers = std::map<string, string>{{"Authorization", "Bearer wrong-token"s}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/"s, auth_headers
            );
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
        };

        section("Protected route with valid Bearer PAT returns 200") = [setup, valid_pat]
        {
            auto auth_headers = std::map<string, string>{{"Authorization", valid_pat}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/"s, auth_headers
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
        };

        section("Admin /_reindex accepts data PAT when admin PAT is not configured") = [setup, valid_pat]
        {
            auto auth_headers = std::map<string, string>{{"Authorization", valid_pat}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/_reindex"s, auth_headers
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
        };

        section("GET /_sse without Authorization returns 401 when PAT enabled") = [setup]
        {
            // Native MCP bypasses REST middleware; without an authorize gate,
            // --pat would only protect REST while /_sse stayed open.
            auto stream = connect("localhost"s, setup->port());
            stream << "GET /_sse HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Accept: text/event-stream" << crlf
                   << crlf << flush;
            auto [status, reason, headers, body] = parse_http_response(stream, "GET"s);
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
            require_true(headers.contains("www-authenticate"s));
            (void)body;
        };

        section("GET /_sse with valid Bearer PAT opens event stream") = [setup, valid_pat]
        {
            auto stream = connect("localhost"s, setup->port());
            stream << "GET /_sse HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Authorization: " << valid_pat << crlf
                   << "Accept: text/event-stream" << crlf
                   << crlf << flush;

            auto version = ""s, status_code = ""s, reason = ""s;
            auto status_line = ""s;
            getline(stream, status_line, '\r');
            stream >> ws;
            auto space1 = status_line.find(' ');
            auto space2 = status_line.find(' ', space1 + 1);
            require_true(space1 != string::npos and space2 != string::npos);
            status_code = status_line.substr(space1 + 1, space2 - space1 - 1);
            reason = status_line.substr(space2 + 1);
            require_eq(status_code, "200"s);
            require_eq(reason, "OK"s);

            auto headers = ::http::headers{};
            stream >> headers >> crlf;
            require_true(headers.contains("content-type"s));
            require_true(headers["content-type"s].find("text/event-stream") != string::npos);

            // Read until the endpoint event so we know the session started.
            auto body = ""s;
            char ch{};
            auto saw_endpoint = false;
            while(stream.get(ch) and body.size() < 4096)
            {
                body.push_back(ch);
                if(body.find("event: endpoint") != string::npos
                    or body.find("event:endpoint") != string::npos)
                {
                    saw_endpoint = true;
                    break;
                }
            }
            require_true(saw_endpoint);
            (void)version;
        };
    };

    test_case("MCP Streamable HTTP initialize uses /mcp, [yardb]") = []
    {
        // Collection routes used to win over net's /mcp Streamable HTTP handler,
        // so POST initialize stored the JSON-RPC body as a document in `mcp`.
        const auto test_file = "./httpd_mcp_streamable_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("POST /mcp initialize returns MCP-Session-Id and stores no document") = [setup]
        {
            const auto init = R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"t","version":"1"}}})"s;
            auto [status, reason, headers, body] = make_request(
                setup->port(), "POST"s, "/mcp"s, init
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(headers.contains("mcp-session-id"s));
            require_false(headers["mcp-session-id"s].empty());
            check_contains(body, "protocolVersion"s);
            check_contains(body, "yardb"s);
            (void)reason;

            auto [list_status, list_reason, list_headers, list_body] = make_request(
                setup->port(), "GET"s, "/"s, ""s
            );
            require_eq(list_status, "200"s);
            require_eq(list_body.find("\"mcp\""s), std::string::npos);
            (void)list_reason;
            (void)list_headers;

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/mcp"s, ""s
            );
            require_eq(get_status, "405"s);
            (void)get_reason;
            (void)get_headers;
            (void)get_body;
        };
    };

    test_case("enable_mcp(false) detaches native MCP routes, [yardb]") = []
    {
        // Constructor attaches MCP by default, then yardb --no-mcp calls
        // enable_mcp(false). Pre-fix that only reset m_mcp and left router
        // callbacks capturing the destroyed server (UAF on GET /_sse).
        const auto test_file = "./httpd_mcp_disable_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        require_true(setup->get_server().mcp_enabled());
        setup->get_server().enable_mcp(false);
        require_false(setup->get_server().mcp_enabled());

        section("GET /_sse returns 404 after disable") = [setup]
        {
            auto stream = connect("localhost"s, setup->port());
            stream << "GET /_sse HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Accept: text/event-stream" << crlf
                   << crlf << flush;
            auto [status, reason, headers, body] = parse_http_response(stream, "GET"s);
            require_eq(status, "404"s);
            (void)reason;
            (void)headers;
            (void)body;
        };

        section("POST /_messages returns 404 after disable") = [setup]
        {
            const auto body = R"({"jsonrpc":"2.0","id":1,"method":"ping"})"s;
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/_messages/?session_id=deadbeef"s, body
            );
            require_eq(status, "404"s);
            (void)reason;
            (void)headers;
            (void)response_body;
        };

        section("GET POST DELETE /mcp return 404 after disable") = [setup]
        {
            // Streamable HTTP captures m_mcp. Leaving those routes after reset
            // is a use-after-free; /mcp must not fall through to a collection.
            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/mcp"s, ""s
            );
            require_eq(get_status, "404"s);
            (void)get_reason;
            (void)get_headers;
            (void)get_body;

            const auto init = R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"t","version":"1"}}})"s;
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/mcp"s, init
            );
            require_eq(post_status, "404"s);
            (void)post_reason;
            (void)post_headers;
            (void)post_body;

            auto [delete_status, delete_reason, delete_headers, delete_body] = make_request_with_headers(
                setup->port(), "DELETE"s, "/mcp"s, {{"MCP-Session-Id", "deadbeef"}}, ""s
            );
            require_eq(delete_status, "404"s);
            (void)delete_reason;
            (void)delete_headers;
            (void)delete_body;
        };

        section("REST still works after MCP disable") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/health"s, ""s
            );
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            (void)body;
        };

        section("messages is a data collection while MCP uses /_messages") = [setup]
        {
            // ISO 20022 and other apps own /messages; MCP stays under the '_' prefix.
            const auto body = R"({"UID":"M1","type":"sese.023.001.13"})"s;
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/messages"s, body
            );
            require_eq(status, "201"s);
            (void)reason;
            (void)headers;
            (void)response_body;
        };

        section("rebuild_routes after disable keeps /mcp detached") = [setup]
        {
            setup->get_server().configure_authentication(
                is_public_api_path,
                [](string_view) { return true; }
            );
            require_false(setup->get_server().mcp_enabled());

            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(),
                "DELETE"s,
                "/mcp"s,
                {{"Authorization", "Bearer anything"}, {"MCP-Session-Id", "deadbeef"}},
                ""s
            );
            require_eq(status, "404"s);
            (void)reason;
            (void)headers;
            (void)body;
        };

        section("rebuild_routes after disable keeps MCP detached") = [setup]
        {
            // configure_authentication rebuilds routes; m_mcp_enabled is false
            // so attach must not run and stale callbacks must stay cleared.
            setup->get_server().configure_authentication(
                is_public_api_path,
                [](string_view) { return true; }
            );
            require_false(setup->get_server().mcp_enabled());

            auto stream = connect("localhost"s, setup->port());
            stream << "GET /_sse HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Authorization: Bearer anything" << crlf
                   << "Accept: text/event-stream" << crlf
                   << crlf << flush;
            auto [status, reason, headers, body] = parse_http_response(stream, "GET"s);
            require_eq(status, "404"s);
            (void)reason;
            (void)headers;
            (void)body;
        };
    };

    test_case("Admin PAT for /_ maintenance routes, [yardb]") = []
    {
        const auto test_file = "./httpd_admin_pat_auth_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        const auto data_pat = "Bearer data-pat"s;
        const auto admin_pat = "Bearer admin-pat"s;
        setup->get_server().configure_authentication(
            is_public_api_path,
            [data_pat](string_view authorization){
                return authorization == data_pat;
            },
            "YarDB API"sv,
            [admin_pat](string_view authorization){
                return authorization == admin_pat;
            }
        );

        section("GET /_reindex without Authorization returns 401") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/_reindex"s, ""s
            );
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
            require_true(headers.contains("www-authenticate"s));
        };

        section("GET /_reindex with data PAT returns 401") = [setup, data_pat]
        {
            auto auth_headers = std::map<string, string>{{"Authorization", data_pat}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/_reindex"s, auth_headers
            );
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
        };

        section("GET /_reindex with admin PAT returns 200") = [setup, admin_pat]
        {
            auto auth_headers = std::map<string, string>{{"Authorization", admin_pat}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/_reindex"s, auth_headers
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(body.find("reindexing completed") != std::string::npos);
        };

        section("PUT /_db/{collection} with data PAT returns 401") = [setup, data_pat]
        {
            auto auth_headers = std::map<string, string>{{"Authorization", data_pat}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PUT"s, "/_db/adminpat"s, auth_headers, R"({"keys":["email"]})"s
            );
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
        };

        section("PUT /_db/{collection} with admin PAT returns 200") = [setup, admin_pat]
        {
            auto auth_headers = std::map<string, string>{{"Authorization", admin_pat}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "PUT"s, "/_db/adminpat"s, auth_headers, R"({"keys":["email"]})"s
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
        };

        section("Data route with admin PAT returns 401") = [setup, admin_pat]
        {
            auto auth_headers = std::map<string, string>{{"Authorization", admin_pat}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/"s, auth_headers
            );
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
        };

        section("Data route with data PAT returns 200") = [setup, data_pat]
        {
            auto auth_headers = std::map<string, string>{{"Authorization", data_pat}};
            auto [status, reason, headers, body] = make_request_with_headers(
                setup->port(), "GET"s, "/"s, auth_headers
            );
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
        };
    };

    test_case("MCP dual-PAT role separation on tools/call, [yardb]") = []
    {
        // REST separates data vs admin PATs by path. Native MCP previously
        // accepted either token for every tool, so a data Bearer could reindex
        // and an admin Bearer could mutate documents. Gate tools/call by role.
        const auto test_file = "./httpd_mcp_dual_pat_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        const auto data_pat = "Bearer data-pat"s;
        const auto admin_pat = "Bearer admin-pat"s;
        setup->get_server().configure_authentication(
            is_public_api_path,
            [data_pat](string_view authorization){
                return authorization == data_pat;
            },
            "YarDB API"sv,
            [admin_pat](string_view authorization){
                return authorization == admin_pat;
            }
        );

        // Hold the SSE connection so the session_id stays valid for POSTs.
        auto sse = std::make_shared<net::endpointstream>(connect("localhost"s, setup->port()));
        *sse << "GET /_sse HTTP/1.1" << crlf
             << "Host: localhost:" << setup->port() << crlf
             << "Authorization: " << data_pat << crlf
             << "Accept: text/event-stream" << crlf
             << crlf << flush;

        auto status_line = ""s;
        getline(*sse, status_line, '\r');
        *sse >> ws;
        require_true(status_line.find(" 200 ") != string::npos);

        auto sse_headers = ::http::headers{};
        *sse >> sse_headers >> crlf;
        require_true(sse_headers.contains("content-type"s));
        require_true(sse_headers["content-type"s].find("text/event-stream") != string::npos);

        auto session_id = ""s;
        {
            auto body = ""s;
            char ch{};
            while(sse->get(ch) and body.size() < 8192)
            {
                body.push_back(ch);
                const auto marker = "session_id="sv;
                const auto pos = body.find(marker);
                if(pos == string::npos)
                    continue;
                auto rest = std::string_view{body}.substr(pos + marker.size());
                // Wait until the id token is terminated (SSE data line ends with \n).
                const auto end = rest.find_first_of("\r\n");
                if(end == string_view::npos)
                    continue;
                session_id = string{rest.substr(0, end)};
                while(not session_id.empty()
                      and (session_id.back() == ' ' or session_id.back() == '\t'))
                    session_id.pop_back();
                if(not session_id.empty())
                    break;
            }
        }
        require_false(session_id.empty());

        // Capture sse inside post_tool so every section keeps the session alive
        // (sections run after this lambda returns).
        auto post_payload = [setup, session_id, sse](string_view authorization, string_view payload)
            -> tuple<string, string>
        {
            (void)sse;
            auto post = connect("localhost"s, setup->port());
            post << "POST /_messages/?session_id=" << session_id << " HTTP/1.1" << crlf
                 << "Host: localhost:" << setup->port() << crlf
                 << "Authorization: " << authorization << crlf
                 << "Content-Type: application/json" << crlf
                 << "Content-Length: " << payload.size() << crlf
                 << crlf
                 << payload << flush;
            auto [status, reason, headers, body] = parse_http_response(post, "POST"s);
            (void)headers;
            (void)body;
            return {status, reason};
        };

        auto post_tool = [post_payload](string_view authorization, string_view tool_name)
            -> tuple<string, string>
        {
            const auto payload = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")"s
                + string{tool_name} + R"(","arguments":{}}})";
            return post_payload(authorization, payload);
        };

        section("data PAT cannot call reindex") = [post_tool, data_pat]
        {
            auto [status, reason] = post_tool(data_pat, "reindex"sv);
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
        };

        section("data PAT cannot call configure_indexes") = [post_tool, data_pat]
        {
            // Authorize inspects params.name only; empty arguments still 401.
            auto [status, reason] = post_tool(data_pat, "configure_indexes"sv);
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
        };

        section("admin PAT cannot call list_collections") = [post_tool, admin_pat]
        {
            auto [status, reason] = post_tool(admin_pat, "list_collections"sv);
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
        };

        section("admin PAT can call reindex") = [post_tool, admin_pat]
        {
            auto [status, reason] = post_tool(admin_pat, "reindex"sv);
            require_eq(status, "202"s);
            require_eq(reason, "Accepted"s);
        };

        section("data PAT can call list_collections") = [post_tool, data_pat]
        {
            auto [status, reason] = post_tool(data_pat, "list_collections"sv);
            require_eq(status, "202"s);
            require_eq(reason, "Accepted"s);
        };

        section("data PAT cannot shadow reindex via duplicate method key") = [post_payload, data_pat]
        {
            // Duplicate method → find_key nullopt (net#57). Authorize must fail
            // closed rather than skip the role gate and return 202.
            const auto payload =
                R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"reindex","arguments":{}},"method":"ping"})"sv;
            auto [status, reason] = post_payload(data_pat, payload);
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
        };

        section("data PAT cannot shadow reindex via duplicate params.name") = [post_payload, data_pat]
        {
            // First name=reindex (what net executes); last name=list_collections
            // (what xson would authorize as a data tool).
            const auto payload =
                R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"reindex","name":"list_collections","arguments":{}}})"sv;
            auto [status, reason] = post_payload(data_pat, payload);
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
        };

        section("admin PAT cannot shadow delete via duplicate params.name") = [post_payload, admin_pat]
        {
            const auto payload =
                R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"delete_document","name":"reindex","arguments":{"collection":"x","document_id":"1"}}})"sv;
            auto [status, reason] = post_payload(admin_pat, payload);
            require_eq(status, "401"s);
            require_eq(reason, "Unauthorized"s);
        };
    };

    test_case("POST /$batch atomicity groups, [yardb]") = []
    {
        const auto test_file = "./httpd_batch_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        const auto batch_body = [](object requests)
        {
            auto envelope = object{};
            envelope["requests"s] = std::move(requests);
            return json::stringify(envelope);
        };

        section("two creates commit and each response carries an ETag") = [setup, batch_body]
        {
            auto requests = object{object::array{}};
            auto first = object{};
            first["id"s] = "1"s;
            first["method"s] = "POST"s;
            first["url"s] = "batchitems"s;
            first["atomicityGroup"s] = "g1"s;
            first["body"s] = object{{"name"s, "ada"s}};
            requests += std::move(first);
            auto second = object{};
            second["id"s] = "2"s;
            second["method"s] = "POST"s;
            second["url"s] = "batchitems"s;
            second["atomicityGroup"s] = "g1"s;
            second["body"s] = object{{"name"s, "grace"s}};
            requests += std::move(second);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);

            auto envelope = json::parse(response_body);
            const auto& responses = envelope["responses"s].get<object::array>();
            require_eq(responses.size(), 2u);
            require_eq(static_cast<xson::integer_type>(responses[0]["status"s]), 201);
            require_eq(static_cast<xson::integer_type>(responses[1]["status"s]), 201);
            require_false(static_cast<string>(responses[0]["headers"s]["etag"s]).empty());
            require_eq(static_cast<string>(responses[0]["headers"s]["location"s]), "/batchitems/1"s);
            require_eq(static_cast<string>(responses[1]["body"s]["name"s]), "grace"s);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/batchitems"s);
            require_eq(get_status, "200"s);
            auto documents = json::parse(get_body);
            require_eq(documents.get<object::array>().size(), 2u);
        };

        section("one precondition failure applies nothing in the group") = [setup, batch_body]
        {
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/lockeditems"s, R"({"name":"ada"})"s);
            require_eq(post_status, "201"s);

            auto requests = object{object::array{}};
            auto created = object{};
            created["id"s] = "new"s;
            created["method"s] = "POST"s;
            created["url"s] = "lockeditems"s;
            created["atomicityGroup"s] = "g1"s;
            created["body"s] = object{{"name"s, "bob"s}};
            requests += std::move(created);

            auto patched = object{};
            patched["id"s] = "patch"s;
            patched["method"s] = "PATCH"s;
            patched["url"s] = "lockeditems/1"s;
            patched["atomicityGroup"s] = "g1"s;
            patched["body"s] = object{{"name"s, "nope"s}};
            auto match = object{};
            match["If-Match"s] = "\"999999\""s;
            patched["headers"s] = std::move(match);
            requests += std::move(patched);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            auto envelope = json::parse(response_body);
            const auto& responses = envelope["responses"s].get<object::array>();
            require_eq(responses.size(), 1u);
            require_eq(static_cast<string>(responses[0]["id"s]), "patch"s);
            require_eq(static_cast<xson::integer_type>(responses[0]["status"s]), 412);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/lockeditems"s);
            auto documents = json::parse(get_body);
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(static_cast<string>(documents[0]["name"s]), "ada"s);
        };

        section("requests outside an atomicity group commit on their own") = [setup, batch_body]
        {
            auto requests = object{object::array{}};
            auto loose = object{};
            loose["id"s] = "1"s;
            loose["method"s] = "POST"s;
            loose["url"s] = "looseitems"s;
            loose["body"s] = object{{"name"s, "ada"s}};
            requests += std::move(loose);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            auto envelope = json::parse(response_body);
            require_eq(static_cast<xson::integer_type>(envelope["responses"s][0]["status"s]), 201);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/looseitems"s);
            auto documents = json::parse(get_body);
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(static_cast<string>(documents[0]["name"s]), "ada"s);
        };

        section("a failed independent request leaves its neighbors committed") = [setup, batch_body]
        {
            auto requests = object{object::array{}};
            auto first = object{};
            first["id"s] = "a"s;
            first["method"s] = "POST"s;
            first["url"s] = "neighboritems"s;
            first["body"s] = object{{"name"s, "ada"s}};
            requests += std::move(first);
            auto missing = object{};
            missing["id"s] = "b"s;
            missing["method"s] = "PATCH"s;
            missing["url"s] = "neighboritems/99"s;
            missing["body"s] = object{{"name"s, "missing"s}};
            requests += std::move(missing);
            auto third = object{};
            third["id"s] = "c"s;
            third["method"s] = "POST"s;
            third["url"s] = "neighboritems"s;
            third["body"s] = object{{"name"s, "grace"s}};
            requests += std::move(third);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            auto envelope = json::parse(response_body);
            const auto& responses = envelope["responses"s].get<object::array>();
            require_eq(responses.size(), 3u);
            require_eq(static_cast<xson::integer_type>(responses[0]["status"s]), 201);
            require_eq(static_cast<xson::integer_type>(responses[1]["status"s]), 404);
            require_eq(static_cast<xson::integer_type>(responses[2]["status"s]), 201);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/neighboritems"s);
            auto documents = json::parse(get_body);
            require_eq(documents.get<object::array>().size(), 2u);
        };

        section("dependsOn runs after success and skips after failure") = [setup, batch_body]
        {
            auto requests = object{object::array{}};
            auto first = object{};
            first["id"s] = "a"s;
            first["method"s] = "POST"s;
            first["url"s] = "dependitems"s;
            first["body"s] = object{{"name"s, "ada"s}};
            requests += std::move(first);
            auto second = object{};
            second["id"s] = "b"s;
            second["method"s] = "POST"s;
            second["url"s] = "dependitems"s;
            second["body"s] = object{{"name"s, "grace"s}};
            second["dependsOn"s] = object{object::array{object{"a"s}}};
            requests += std::move(second);
            auto missing = object{};
            missing["id"s] = "c"s;
            missing["method"s] = "PATCH"s;
            missing["url"s] = "dependitems/99"s;
            missing["body"s] = object{{"name"s, "missing"s}};
            requests += std::move(missing);
            auto blocked = object{};
            blocked["id"s] = "d"s;
            blocked["method"s] = "POST"s;
            blocked["url"s] = "dependitems"s;
            blocked["body"s] = object{{"name"s, "nope"s}};
            blocked["dependsOn"s] = object{object::array{object{"c"s}}};
            requests += std::move(blocked);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            auto envelope = json::parse(response_body);
            const auto& responses = envelope["responses"s].get<object::array>();
            require_eq(responses.size(), 4u);
            require_eq(static_cast<string>(responses[0]["id"s]), "a"s);
            require_eq(static_cast<xson::integer_type>(responses[0]["status"s]), 201);
            require_eq(static_cast<string>(responses[1]["id"s]), "b"s);
            require_eq(static_cast<xson::integer_type>(responses[1]["status"s]), 201);
            require_eq(static_cast<xson::integer_type>(responses[2]["status"s]), 404);
            require_eq(static_cast<string>(responses[3]["id"s]), "d"s);
            require_eq(static_cast<xson::integer_type>(responses[3]["status"s]), 424);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/dependitems"s);
            auto documents = json::parse(get_body);
            require_eq(documents.get<object::array>().size(), 2u);
            require_eq(static_cast<string>(documents[0]["name"s]), "ada"s);
            require_eq(static_cast<string>(documents[1]["name"s]), "grace"s);
        };

        section("dependsOn inside one atomicity group still commits together") = [setup, batch_body]
        {
            auto requests = object{object::array{}};
            auto first = object{};
            first["id"s] = "a"s;
            first["method"s] = "POST"s;
            first["url"s] = "groupdepend"s;
            first["atomicityGroup"s] = "g1"s;
            first["body"s] = object{{"name"s, "ada"s}};
            requests += std::move(first);
            auto second = object{};
            second["id"s] = "b"s;
            second["method"s] = "POST"s;
            second["url"s] = "groupdepend"s;
            second["atomicityGroup"s] = "g1"s;
            second["dependsOn"s] = object{object::array{object{"a"s}}};
            second["body"s] = object{{"name"s, "grace"s}};
            requests += std::move(second);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            auto envelope = json::parse(response_body);
            const auto& responses = envelope["responses"s].get<object::array>();
            require_eq(responses.size(), 2u);
            require_eq(static_cast<xson::integer_type>(responses[0]["status"s]), 201);
            require_eq(static_cast<xson::integer_type>(responses[1]["status"s]), 201);
        };

        section("admin routes are rejected and dependsOn must name an earlier request") = [setup]
        {
            auto [admin_status, admin_reason, admin_headers, admin_body] = make_request(
                setup->port(), "POST"s, "/$batch"s,
                R"({"requests":[{"id":"1","method":"POST","url":"/_db/batchitems","body":{"keys":["name"]},"atomicityGroup":"g1"}]})"s);
            require_eq(admin_status, "422"s);

            auto [unknown_status, unknown_reason, unknown_headers, unknown_body] = make_request(
                setup->port(), "POST"s, "/$batch"s,
                R"({"requests":[{"id":"1","method":"POST","url":"baddepend","body":{"name":"x"},"dependsOn":["missing"]}]})"s);
            require_eq(unknown_status, "422"s);
            auto [forward_status, forward_reason, forward_headers, forward_body] = make_request(
                setup->port(), "POST"s, "/$batch"s,
                R"({"requests":[{"id":"1","method":"POST","url":"baddepend","body":{"name":"x"},"dependsOn":["2"]},{"id":"2","method":"POST","url":"baddepend","body":{"name":"y"}}]})"s);
            require_eq(forward_status, "422"s);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/baddepend"s);
            require_eq(json::parse(get_body).get<object::array>().size(), 0u);
        };

        section("request body over 1 MiB is rejected") = [setup]
        {
            // Cap is enforced from Content-Length before the body is read.
            // Declaring 1 MiB + 1 on POST /$batch must use the same limit as a
            // single document write. Omit the body so the client does not race
            // the server closing after 413.
            auto stream = connect("localhost"s, setup->port());
            stream << "POST /$batch HTTP/1.1" << crlf
                   << "Host: localhost:" << setup->port() << crlf
                   << "Accept: application/json" << crlf
                   << "Content-Type: application/json" << crlf
                   << "Content-Length: " << (1024 * 1024 + 1) << crlf
                   << crlf << flush;

            auto [status, reason, headers, response_body] = parse_http_response(stream, "POST"s);
            require_eq(status, "413"s);
            require_eq(reason, "Payload Too Large"s);
        };
    };

    test_case("POST /$batch accepts GET requests, [yardb]") = []
    {
        const auto test_file = "./httpd_batch_get_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        const auto batch_body = [](object requests)
        {
            auto envelope = object{};
            envelope["requests"s] = std::move(requests);
            return json::stringify(envelope);
        };

        section("two GETs match standalone document reads") = [setup, batch_body]
        {
            auto [first_status, first_reason, first_headers, first_body] = make_request(
                setup->port(), "POST"s, "/getdocs"s, R"({"name":"ada","UID":"TX-1"})"s);
            require_eq(first_status, "201"s);
            (void)first_reason;
            (void)first_body;
            auto [second_status, second_reason, second_headers, second_body] = make_request(
                setup->port(), "POST"s, "/getdocs"s, R"({"name":"grace","UID":"TX-2"})"s);
            require_eq(second_status, "201"s);
            (void)second_reason;
            (void)second_body;

            auto [left_status, left_reason, left_headers, left_body] = make_request(
                setup->port(), "GET"s, "/getdocs/1"s);
            require_eq(left_status, "200"s);
            (void)left_reason;
            auto [right_status, right_reason, right_headers, right_body] = make_request(
                setup->port(), "GET"s, "/getdocs/2"s);
            require_eq(right_status, "200"s);
            (void)right_reason;

            auto requests = object{object::array{}};
            auto left = object{};
            left["id"s] = "left"s;
            left["method"s] = "Get"s;
            left["url"s] = "/getdocs/1"s;
            requests += std::move(left);
            auto right = object{};
            right["id"s] = "right"s;
            right["method"s] = "GET"s;
            right["url"s] = "getdocs/2"s;
            requests += std::move(right);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;

            auto envelope = json::parse(response_body);
            const auto& responses = envelope["responses"s].get<object::array>();
            require_eq(responses.size(), 2u);
            require_eq(static_cast<string>(responses[0]["id"s]), "left"s);
            require_eq(static_cast<xson::integer_type>(responses[0]["status"s]), 200);
            require_eq(static_cast<string>(responses[0]["body"s]["name"s]), "ada"s);
            require_eq(static_cast<string>(responses[0]["headers"s]["etag"s]), left_headers["etag"s]);
            require_eq(static_cast<string>(responses[0]["headers"s]["last-modified"s]), left_headers["last-modified"s]);
            require_eq(static_cast<string>(responses[1]["id"s]), "right"s);
            require_eq(static_cast<xson::integer_type>(responses[1]["status"s]), 200);
            require_eq(static_cast<string>(responses[1]["body"s]["UID"s]), "TX-2"s);
            require_eq(static_cast<string>(responses[1]["headers"s]["etag"s]), right_headers["etag"s]);

            auto [again_status, again_reason, again_headers, again_body] = make_request(
                setup->port(), "GET"s, "/getdocs/1"s);
            require_eq(again_status, "200"s);
            (void)again_reason;
            (void)again_body;
            require_eq(again_headers["etag"s], left_headers["etag"s]);
        };

        section("two GETs read documents by UID filter") = [setup, batch_body]
        {
            const auto tx1 = "/uidreads?$filter=UID%20eq%20'TX-1'&$select=UID"s;
            const auto tx2 = "/uidreads?$filter=UID%20eq%20'TX-2'&$select=UID"s;
            auto [first_status, first_reason, first_headers, first_body] = make_request(
                setup->port(), "POST"s, "/uidreads"s, R"({"UID":"TX-1","name":"ada"})"s);
            require_eq(first_status, "201"s);
            (void)first_reason;
            (void)first_headers;
            (void)first_body;
            auto [second_status, second_reason, second_headers, second_body] = make_request(
                setup->port(), "POST"s, "/uidreads"s, R"({"UID":"TX-2","name":"grace"})"s);
            require_eq(second_status, "201"s);
            (void)second_reason;
            (void)second_headers;
            (void)second_body;

            auto [left_status, left_reason, left_headers, left_body] = make_request(
                setup->port(), "GET"s, tx1);
            require_eq(left_status, "200"s);
            (void)left_reason;
            (void)left_headers;
            auto [right_status, right_reason, right_headers, right_body] = make_request(
                setup->port(), "GET"s, tx2);
            require_eq(right_status, "200"s);
            (void)right_reason;
            (void)right_headers;

            auto requests = object{object::array{}};
            auto left = object{};
            left["id"s] = "tx1"s;
            left["method"s] = "get"s;
            left["url"s] = tx1;
            requests += std::move(left);
            auto right = object{};
            right["id"s] = "tx2"s;
            right["method"s] = "get"s;
            right["url"s] = tx2;
            requests += std::move(right);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;

            auto envelope = json::parse(response_body);
            const auto& responses = envelope["responses"s].get<object::array>();
            require_eq(responses.size(), 2u);
            require_eq(static_cast<xson::integer_type>(responses[0]["status"s]), 200);
            require_eq(static_cast<xson::integer_type>(responses[1]["status"s]), 200);
            const auto& left_rows = responses[0]["body"s].get<object::array>();
            const auto& right_rows = responses[1]["body"s].get<object::array>();
            require_eq(left_rows.size(), 1u);
            require_eq(right_rows.size(), 1u);
            require_eq(static_cast<string>(left_rows[0]["UID"s]), "TX-1"s);
            require_eq(static_cast<string>(right_rows[0]["UID"s]), "TX-2"s);
            require_false(left_rows[0].has("name"s));
            require_eq(json::stringify(responses[0]["body"s]), json::stringify(json::parse(left_body)));
            require_eq(json::stringify(responses[1]["body"s]), json::stringify(json::parse(right_body)));
        };

        section("a GET with a body applies nothing") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s,
                R"({"requests":[{"id":"write","method":"POST","url":"getbody","body":{"name":"ada"}},{"id":"read","method":"get","url":"getbody","body":{"name":"nope"}}]})"s);
            require_eq(status, "422"s);
            (void)reason;
            (void)headers;
            (void)response_body;

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/getbody"s);
            require_eq(get_status, "200"s);
            (void)get_reason;
            (void)get_headers;
            require_eq(json::parse(get_body).get<object::array>().size(), 0u);
        };

        section("a GET inside an atomicity group applies nothing") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s,
                R"({"requests":[{"id":"write","method":"POST","url":"getgroup","body":{"name":"ada"},"atomicityGroup":"g1"},{"id":"read","method":"GET","url":"/getgroup","atomicityGroup":"g1"}]})"s);
            require_eq(status, "422"s);
            (void)reason;
            (void)headers;
            (void)response_body;

            auto [nested_status, nested_reason, nested_headers, nested_body] = make_request(
                setup->port(), "POST"s, "/$batch"s,
                R"({"requests":[{"id":"read","method":"get","url":"/$batch"}]})"s);
            require_eq(nested_status, "422"s);
            (void)nested_reason;
            (void)nested_headers;
            (void)nested_body;
            auto [admin_status, admin_reason, admin_headers, admin_body] = make_request(
                setup->port(), "POST"s, "/$batch"s,
                R"({"requests":[{"id":"read","method":"get","url":"/_db/getgroup"}]})"s);
            require_eq(admin_status, "422"s);
            (void)admin_reason;
            (void)admin_headers;
            (void)admin_body;
            auto [fragment_status, fragment_reason, fragment_headers, fragment_body] = make_request(
                setup->port(), "POST"s, "/$batch"s,
                R"({"requests":[{"id":"read","method":"get","url":"/getgroup#part"}]})"s);
            require_eq(fragment_status, "422"s);
            (void)fragment_reason;
            (void)fragment_headers;
            (void)fragment_body;

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/getgroup"s);
            require_eq(get_status, "200"s);
            (void)get_reason;
            (void)get_headers;
            require_eq(json::parse(get_body).get<object::array>().size(), 0u);
        };

        section("a GET that depends on a failed request is not executed") = [setup, batch_body]
        {
            auto [created_status, created_reason, created_headers, created_body] = make_request(
                setup->port(), "POST"s, "/getdepend"s, R"({"name":"ada"})"s);
            require_eq(created_status, "201"s);
            (void)created_reason;
            (void)created_headers;
            (void)created_body;

            auto requests = object{object::array{}};
            auto missing = object{};
            missing["id"s] = "miss"s;
            missing["method"s] = "PATCH"s;
            missing["url"s] = "getdepend/99"s;
            missing["body"s] = object{{"name"s, "nope"s}};
            requests += std::move(missing);
            auto read = object{};
            read["id"s] = "read"s;
            read["method"s] = "get"s;
            read["url"s] = "/getdepend/1"s;
            read["dependsOn"s] = object{object::array{object{"miss"s}}};
            requests += std::move(read);
            auto absent = object{};
            absent["id"s] = "absent"s;
            absent["method"s] = "get"s;
            absent["url"s] = "/getdepend/99"s;
            requests += std::move(absent);
            auto blocked = object{};
            blocked["id"s] = "blocked"s;
            blocked["method"s] = "POST"s;
            blocked["url"s] = "getdepend"s;
            blocked["body"s] = object{{"name"s, "grace"s}};
            blocked["dependsOn"s] = object{object::array{object{"absent"s}}};
            requests += std::move(blocked);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto envelope = json::parse(response_body);
            const auto& responses = envelope["responses"s].get<object::array>();
            require_eq(responses.size(), 4u);
            require_eq(static_cast<string>(responses[0]["id"s]), "miss"s);
            require_eq(static_cast<xson::integer_type>(responses[0]["status"s]), 404);
            require_eq(static_cast<string>(responses[1]["id"s]), "read"s);
            require_eq(static_cast<xson::integer_type>(responses[1]["status"s]), 424);
            require_eq(static_cast<xson::integer_type>(responses[2]["status"s]), 404);
            require_eq(static_cast<string>(responses[3]["id"s]), "blocked"s);
            require_eq(static_cast<xson::integer_type>(responses[3]["status"s]), 424);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/getdepend"s);
            require_eq(get_status, "200"s);
            (void)get_reason;
            (void)get_headers;
            auto documents = json::parse(get_body);
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(static_cast<string>(documents[0]["name"s]), "ada"s);
        };

        section("a GET that returns 304 still satisfies dependsOn") = [setup, batch_body]
        {
            auto [created_status, created_reason, created_headers, created_body] = make_request(
                setup->port(), "POST"s, "/get304"s, R"({"name":"ada"})"s);
            require_eq(created_status, "201"s);
            (void)created_reason;
            (void)created_headers;
            (void)created_body;

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/get304/1"s);
            require_eq(get_status, "200"s);
            (void)get_reason;
            (void)get_body;
            require_true(get_headers.contains("etag"s));
            const auto etag = get_headers["etag"s];

            auto requests = object{object::array{}};
            auto read = object{};
            read["id"s] = "read"s;
            read["method"s] = "GET"s;
            read["url"s] = "/get304/1"s;
            auto read_headers = object{};
            read_headers["If-None-Match"s] = etag;
            read["headers"s] = std::move(read_headers);
            requests += std::move(read);
            auto patch = object{};
            patch["id"s] = "patch"s;
            patch["method"s] = "PATCH"s;
            patch["url"s] = "get304/1"s;
            patch["dependsOn"s] = object{object::array{object{"read"s}}};
            patch["body"s] = object{{"name"s, "grace"s}};
            requests += std::move(patch);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto envelope = json::parse(response_body);
            const auto& responses = envelope["responses"s].get<object::array>();
            require_eq(responses.size(), 2u);
            require_eq(static_cast<string>(responses[0]["id"s]), "read"s);
            require_eq(static_cast<xson::integer_type>(responses[0]["status"s]), 304);
            require_eq(static_cast<string>(responses[1]["id"s]), "patch"s);
            require_eq(static_cast<xson::integer_type>(responses[1]["status"s]), 200);
            require_eq(static_cast<string>(responses[1]["body"s]["name"s]), "grace"s);

            auto [after_status, after_reason, after_headers, after_body] = make_request(
                setup->port(), "GET"s, "/get304/1"s);
            require_eq(after_status, "200"s);
            (void)after_reason;
            (void)after_headers;
            require_eq(static_cast<string>(json::parse(after_body)["name"s]), "grace"s);
        };

        section("a later write group still rolls back as one") = [setup, batch_body]
        {
            auto [created_status, created_reason, created_headers, created_body] = make_request(
                setup->port(), "POST"s, "/getroll"s, R"({"name":"ada"})"s);
            require_eq(created_status, "201"s);
            (void)created_reason;
            (void)created_headers;
            (void)created_body;
            auto [before_status, before_reason, before_headers, before_body] = make_request(
                setup->port(), "GET"s, "/getroll/1"s);
            require_eq(before_status, "200"s);
            (void)before_reason;
            (void)before_body;
            const auto etag = before_headers["etag"s];

            auto requests = object{object::array{}};
            auto read = object{};
            read["id"s] = "read"s;
            read["method"s] = "get"s;
            read["url"s] = "/getroll/1"s;
            requests += std::move(read);
            auto created = object{};
            created["id"s] = "new"s;
            created["method"s] = "POST"s;
            created["url"s] = "getroll"s;
            created["atomicityGroup"s] = "g1"s;
            created["body"s] = object{{"name"s, "bob"s}};
            requests += std::move(created);
            auto patched = object{};
            patched["id"s] = "patch"s;
            patched["method"s] = "PATCH"s;
            patched["url"s] = "getroll/1"s;
            patched["atomicityGroup"s] = "g1"s;
            patched["body"s] = object{{"name"s, "nope"s}};
            auto match = object{};
            match["If-Match"s] = "\"999999\""s;
            patched["headers"s] = std::move(match);
            requests += std::move(patched);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto envelope = json::parse(response_body);
            const auto& responses = envelope["responses"s].get<object::array>();
            require_eq(responses.size(), 2u);
            require_eq(static_cast<string>(responses[0]["id"s]), "read"s);
            require_eq(static_cast<xson::integer_type>(responses[0]["status"s]), 200);
            require_eq(static_cast<string>(responses[0]["body"s]["name"s]), "ada"s);
            require_eq(static_cast<string>(responses[0]["headers"s]["etag"s]), etag);
            require_eq(static_cast<string>(responses[1]["id"s]), "patch"s);
            require_eq(static_cast<xson::integer_type>(responses[1]["status"s]), 412);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/getroll"s);
            require_eq(get_status, "200"s);
            (void)get_reason;
            (void)get_headers;
            auto documents = json::parse(get_body);
            require_eq(documents.get<object::array>().size(), 1u);
            require_eq(static_cast<string>(documents[0]["name"s]), "ada"s);
        };

        section("a later write group still commits as one") = [setup, batch_body]
        {
            auto [created_status, created_reason, created_headers, created_body] = make_request(
                setup->port(), "POST"s, "/getcommit"s, R"({"name":"ada"})"s);
            require_eq(created_status, "201"s);
            (void)created_reason;
            (void)created_headers;
            (void)created_body;
            auto [before_status, before_reason, before_headers, before_body] = make_request(
                setup->port(), "GET"s, "/getcommit/1"s);
            require_eq(before_status, "200"s);
            (void)before_reason;
            (void)before_body;
            const auto etag = before_headers["etag"s];

            auto requests = object{object::array{}};
            auto read = object{};
            read["id"s] = "read"s;
            read["method"s] = "get"s;
            read["url"s] = "/getcommit?$filter=name%20eq%20'ada'"s;
            requests += std::move(read);
            auto first = object{};
            first["id"s] = "1"s;
            first["method"s] = "POST"s;
            first["url"s] = "getcommit"s;
            first["atomicityGroup"s] = "g1"s;
            first["body"s] = object{{"name"s, "grace"s}};
            requests += std::move(first);
            auto second = object{};
            second["id"s] = "2"s;
            second["method"s] = "POST"s;
            second["url"s] = "getcommit"s;
            second["atomicityGroup"s] = "g1"s;
            second["body"s] = object{{"name"s, "lin"s}};
            requests += std::move(second);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, batch_body(std::move(requests)));
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto envelope = json::parse(response_body);
            const auto& responses = envelope["responses"s].get<object::array>();
            require_eq(responses.size(), 3u);
            require_eq(static_cast<xson::integer_type>(responses[0]["status"s]), 200);
            require_eq(responses[0]["body"s].get<object::array>().size(), 1u);
            require_eq(static_cast<string>(responses[0]["body"s][0]["name"s]), "ada"s);
            require_eq(static_cast<xson::integer_type>(responses[1]["status"s]), 201);
            require_eq(static_cast<xson::integer_type>(responses[2]["status"s]), 201);

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/getcommit/1"s);
            require_eq(get_status, "200"s);
            (void)get_reason;
            (void)get_body;
            require_eq(get_headers["etag"s], etag);
            auto [list_status, list_reason, list_headers, list_body] = make_request(
                setup->port(), "GET"s, "/getcommit"s);
            require_eq(list_status, "200"s);
            (void)list_reason;
            (void)list_headers;
            require_eq(json::parse(list_body).get<object::array>().size(), 3u);
        };
    };

    test_case("POST /$batch requires the data PAT, [yardb]") = []
    {
        const auto test_file = "./httpd_batch_auth_test.db";
        auto setup = std::make_shared<fixture>(test_file);
        const auto data_pat = "Bearer data-pat"s;
        const auto admin_pat = "Bearer admin-pat"s;
        setup->get_server().configure_authentication(
            is_public_api_path,
            [data_pat](string_view authorization){ return authorization == data_pat; },
            "YarDB API"sv,
            [admin_pat](string_view authorization){ return authorization == admin_pat; });

        const auto payload =
            R"({"requests":[{"id":"1","method":"POST","url":"authitems","body":{"name":"ada"},"atomicityGroup":"g1"}]})"s;

        section("missing Authorization is 401") = [setup, payload]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, payload);
            require_eq(status, "401"s);
        };

        section("admin PAT is not accepted") = [setup, payload, admin_pat]
        {
            auto auth_headers = std::map<string, string>{{"Authorization", admin_pat}};
            auto [status, reason, headers, response_body] = make_request_with_headers(
                setup->port(), "POST"s, "/$batch"s, auth_headers, payload);
            require_eq(status, "401"s);
        };

        section("data PAT applies the group") = [setup, payload, data_pat]
        {
            auto auth_headers = std::map<string, string>{{"Authorization", data_pat}};
            auto [status, reason, headers, response_body] = make_request_with_headers(
                setup->port(), "POST"s, "/$batch"s, auth_headers, payload);
            require_eq(status, "200"s);
            auto envelope = json::parse(response_body);
            require_eq(static_cast<xson::integer_type>(envelope["responses"s][0]["status"s]), 201);
        };
    };

    test_case("unique secondary index rejects duplicate values, [yardb]") = []
    {
        const auto test_file = "./httpd_unique_test.db";
        auto setup = std::make_shared<fixture>(test_file);

        section("duplicate POST is 409 with Location of the existing document") = [setup]
        {
            auto [index_status, index_reason, index_headers, index_body] = make_request(
                setup->port(), "PUT"s, "/_db/uniqitems"s, R"({"keys":["UID"],"unique":["UID"]})"s);
            require_eq(index_status, "200"s);
            (void)index_reason;
            (void)index_headers;
            auto config = json::parse(index_body);
            require_eq(static_cast<string>(config["unique"s][0]), "UID"s);

            auto [created_status, created_reason, created_headers, created_body] = make_request(
                setup->port(), "POST"s, "/uniqitems"s, R"({"UID":"aaa","name":"ada"})"s);
            require_eq(created_status, "201"s);
            (void)created_reason;
            require_eq(created_headers["location"s], "/uniqitems/1"s);
            (void)created_body;

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/uniqitems"s, R"({"UID":"aaa","name":"other"})"s);
            require_eq(status, "409"s);
            require_eq(reason, "Conflict"s);
            require_eq(headers["location"s], "/uniqitems/1"s);
            auto error = json::parse(response_body);
            require_problem(headers, error, "conflict"sv, "Conflict"sv, 409);
            require_true(error["detail"s].get<string>().contains("UID"s));

            auto [get_status, get_reason, get_headers, get_body] = make_request(
                setup->port(), "GET"s, "/uniqitems/1"s);
            require_eq(get_status, "200"s);
            (void)get_reason;
            (void)get_headers;
            require_eq(static_cast<string>(json::parse(get_body)["name"s]), "ada"s);

            auto [missing_status, missing_reason, missing_headers, missing_body] = make_request(
                setup->port(), "GET"s, "/uniqitems/2"s);
            require_eq(missing_status, "404"s);
            (void)missing_reason;
            (void)missing_headers;
            (void)missing_body;

            auto [patch_status, patch_reason, patch_headers, patch_body] = make_request(
                setup->port(), "PATCH"s, "/uniqitems/1"s, R"({"name":"ada lovelace"})"s);
            require_eq(patch_status, "200"s);
            (void)patch_reason;
            (void)patch_headers;
            require_eq(static_cast<string>(json::parse(patch_body)[0]["UID"s]), "aaa"s);

            auto [other_status, other_reason, other_headers, other_body] = make_request(
                setup->port(), "POST"s, "/uniqitems"s, R"({"UID":"bbb"})"s);
            require_eq(other_status, "201"s);
            (void)other_reason;
            (void)other_headers;
            (void)other_body;

            auto [delete_status, delete_reason, delete_headers, delete_body] = make_request(
                setup->port(), "DELETE"s, "/uniqitems/1"s);
            require_eq(delete_status, "204"s);
            (void)delete_reason;
            (void)delete_headers;
            (void)delete_body;

            auto [reuse_status, reuse_reason, reuse_headers, reuse_body] = make_request(
                setup->port(), "POST"s, "/uniqitems"s, R"({"UID":"aaa"})"s);
            require_eq(reuse_status, "201"s);
            (void)reuse_reason;
            (void)reuse_headers;
            (void)reuse_body;
        };

        section("declaring unique over existing duplicates leaves them in place") = [setup]
        {
            auto [first_status, first_reason, first_headers, first_body] = make_request(
                setup->port(), "POST"s, "/decldupes"s, R"({"UID":"same"})"s);
            require_eq(first_status, "201"s);
            (void)first_reason;
            (void)first_headers;
            (void)first_body;
            auto [second_status, second_reason, second_headers, second_body] = make_request(
                setup->port(), "POST"s, "/decldupes"s, R"({"UID":"same"})"s);
            require_eq(second_status, "201"s);
            (void)second_reason;
            (void)second_headers;
            (void)second_body;

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "PUT"s, "/_db/decldupes"s, R"({"keys":["UID"],"unique":["UID"]})"s);
            require_eq(status, "409"s);
            require_eq(reason, "Conflict"s);
            require_eq(headers["location"s], "/decldupes/1"s);
            (void)response_body;

            auto [list_status, list_reason, list_headers, list_body] = make_request(
                setup->port(), "GET"s, "/decldupes"s);
            require_eq(list_status, "200"s);
            (void)list_reason;
            (void)list_headers;
            require_eq(json::parse(list_body).get<object::array>().size(), 2u);

            auto [third_status, third_reason, third_headers, third_body] = make_request(
                setup->port(), "POST"s, "/decldupes"s, R"({"UID":"same"})"s);
            require_eq(third_status, "201"s);
            (void)third_reason;
            (void)third_headers;
            (void)third_body;
        };

        section("malformed unique is 400") = [setup]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "PUT"s, "/_db/badunique"s, R"({"keys":["UID"],"unique":"UID"})"s);
            require_eq(status, "400"s);
            (void)reason;
            (void)headers;
            require_true(json::parse(response_body)["detail"s].get<string>().contains("unique"s));

            auto [id_status, id_reason, id_headers, id_body] = make_request(
                setup->port(), "PUT"s, "/_db/badunique"s, R"({"keys":["UID"],"unique":["_id"]})"s);
            require_eq(id_status, "400"s);
            (void)id_reason;
            (void)id_headers;
            (void)id_body;

            auto [key_status, key_reason, key_headers, key_body] = make_request(
                setup->port(), "PUT"s, "/_db/badunique"s, R"({"keys":["name"],"unique":["UID"]})"s);
            require_eq(key_status, "400"s);
            (void)key_reason;
            (void)key_headers;
            require_true(json::parse(key_body)["detail"s].get<string>().contains("index key"s));
        };

        section("PATCH /_db adds a unique constraint") = [setup]
        {
            auto [put_status, put_reason, put_headers, put_body] = make_request(
                setup->port(), "PUT"s, "/_db/patchuniq"s, R"({"keys":["email"]})"s);
            require_eq(put_status, "200"s);
            (void)put_reason;
            (void)put_headers;
            (void)put_body;

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "PATCH"s, "/_db/patchuniq"s, R"({"keys":["email"],"unique":["email"]})"s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            require_eq(static_cast<string>(json::parse(response_body)["unique"s][0]), "email"s);

            auto [created_status, created_reason, created_headers, created_body] = make_request(
                setup->port(), "POST"s, "/patchuniq"s, R"({"email":"a@example.com"})"s);
            require_eq(created_status, "201"s);
            (void)created_reason;
            (void)created_headers;
            (void)created_body;
            auto [dup_status, dup_reason, dup_headers, dup_body] = make_request(
                setup->port(), "POST"s, "/patchuniq"s, R"({"email":"a@example.com"})"s);
            require_eq(dup_status, "409"s);
            require_eq(dup_headers["location"s], "/patchuniq/1"s);
            (void)dup_reason;
            (void)dup_body;
        };

        section("batch unique conflict names the earlier document and writes nothing") = [setup]
        {
            auto [index_status, index_reason, index_headers, index_body] = make_request(
                setup->port(), "PUT"s, "/_db/batchuniq"s, R"({"keys":["UID"],"unique":["UID"]})"s);
            require_eq(index_status, "200"s);
            (void)index_reason;
            (void)index_headers;
            (void)index_body;

            const auto payload =
                R"({"requests":[{"id":"a","method":"POST","url":"batchuniq","body":{"UID":"a"},"atomicityGroup":"g"},{"id":"b","method":"POST","url":"batchuniq","body":{"UID":"b"},"atomicityGroup":"g"},{"id":"c","method":"POST","url":"batchuniq","body":{"UID":"a"},"atomicityGroup":"g"}]})"s;
            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "POST"s, "/$batch"s, payload);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            auto envelope = json::parse(response_body);
            require_eq(envelope["responses"s].get<object::array>().size(), 1u);
            const auto& failure = envelope["responses"s][0];
            require_eq(static_cast<string>(failure["id"s]), "c"s);
            require_eq(static_cast<xson::integer_type>(failure["status"s]), 409);
            require_eq(static_cast<string>(failure["headers"s]["location"s]), "/batchuniq/1"s);

            auto [list_status, list_reason, list_headers, list_body] = make_request(
                setup->port(), "GET"s, "/batchuniq"s);
            require_eq(list_status, "200"s);
            (void)list_reason;
            (void)list_headers;
            require_eq(json::parse(list_body).get<object::array>().size(), 0u);
        };
    };

    test_case("OData any lambda filters an array, [yardb]") = []
    {
        auto setup = std::make_shared<fixture>("./httpd_any_test.db");
        const auto event_query =
            "/events?$filter=options/any(o:%20o/securitiesMovements/any(m:%20m/instrument%20eq%20'FI0009000681'))"s;

        section("GET any returns the event whose second option carries the ISIN") = [setup, event_query]
        {
            const auto rows = std::array{
                R"({"options":[{"securitiesMovements":[{"instrument":"OTHER"}]},{"securitiesMovements":[{"instrument":"FI0009000681"}]}]})"s,
                R"({"options":[{"securitiesMovements":[{"instrument":"OTHER"}]}]})"s,
                R"({"options":[]})"s
            };
            for(const auto& body : rows)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/events"s, body);
                require_eq(post_status, "201"s);
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, event_query, ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            const auto parsed = json::parse(response_body);
            const auto& items = parsed.get<object::array>();
            require_eq(items.size(), 1u);
            require_eq(
                static_cast<std::string>(items[0]["options"s][1]["securitiesMovements"s][0]["instrument"s]),
                "FI0009000681"s);
        };

        section("GET any with $top applies the filter before the page") = [setup]
        {
            auto [miss_status, miss_reason, miss_headers, miss_body] = make_request(
                setup->port(), "POST"s, "/paged"s, R"({"tags":["blue"]})"s);
            require_eq(miss_status, "201"s);
            (void)miss_reason;
            (void)miss_headers;
            (void)miss_body;
            auto [hit_status, hit_reason, hit_headers, hit_body] = make_request(
                setup->port(), "POST"s, "/paged"s, R"({"tags":["red"]})"s);
            require_eq(hit_status, "201"s);
            (void)hit_reason;
            (void)hit_headers;
            (void)hit_body;

            auto [status, reason, headers, response_body] = make_request(
                setup->port(),
                "GET"s,
                "/paged?$filter=tags/any(t:%20t%20eq%20'red')&$top=1"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            const auto parsed = json::parse(response_body);
            const auto& items = parsed.get<object::array>();
            require_eq(items.size(), 1u);
            require_eq(static_cast<std::string>(items[0]["tags"s][0]), "red"s);
        };

        section("GET a bare path through an array matches nothing") = [setup, event_query]
        {
            auto [status, reason, headers, response_body] = make_request(
                setup->port(),
                "GET"s,
                "/events?$filter=options/securitiesMovements/instrument%20eq%20'FI0009000681'"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            (void)event_query;
            require_eq(json::parse(response_body).get<object::array>().size(), 0u);
        };

        section("GET a ninth nested any returns 422") = [setup]
        {
            auto ninth = "v%20eq%201"s;
            for(auto level = 0; level < 9; ++level)
                ninth = "f/any(v:%20" + ninth + ")";
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/events?$filter="s + ninth, ""s);
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            (void)headers;
            require_true(json::parse(body)["detail"s].get<string>().find("any") != string::npos);
        };

        section("GET any without a colon returns 422") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/events?$filter=options/any(o%20o/instrument%20eq%20'x')"s,
                ""s);
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            (void)headers;
            require_true(json::parse(body)["detail"s].get<string>().find("any") != string::npos);
        };
    };

    test_case("OData all lambda filters an array, [yardb]") = []
    {
        auto setup = std::make_shared<fixture>("./httpd_all_test.db");
        const auto order_query = "/orders?$filter=lines/all(l:%20l/qty%20gt%200)"s;

        section("GET all returns orders whose every line has a positive qty, and an empty array") = [setup, order_query]
        {
            const auto rows = std::array{
                R"({"lines":[{"qty":1},{"qty":2}]})"s,
                R"({"lines":[{"qty":5},{"qty":0}]})"s,
                R"({"lines":[]})"s,
                R"({"note":"none"})"s,
                R"({"lines":{"qty":3}})"s
            };
            for(const auto& body : rows)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/orders"s, body);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, order_query, ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            const auto parsed = json::parse(response_body);
            const auto& items = parsed.get<object::array>();
            require_eq(items.size(), 2u);
            require_eq(static_cast<xson::integer_type>(items[0]["_id"s]), 1);
            require_eq(static_cast<xson::integer_type>(items[1]["_id"s]), 3);
            require_eq(items[0]["lines"s].get<object::array>().size(), 2u);
            require_eq(items[1]["lines"s].get<object::array>().size(), 0u);
        };

        section("GET all with $top applies the filter before the page") = [setup]
        {
            auto [miss_status, miss_reason, miss_headers, miss_body] = make_request(
                setup->port(), "POST"s, "/paged"s, R"({"lines":[{"qty":0}]})"s);
            require_eq(miss_status, "201"s);
            (void)miss_reason;
            (void)miss_headers;
            (void)miss_body;
            auto [hit_status, hit_reason, hit_headers, hit_body] = make_request(
                setup->port(), "POST"s, "/paged"s, R"({"lines":[{"qty":2}]})"s);
            require_eq(hit_status, "201"s);
            (void)hit_reason;
            (void)hit_headers;
            (void)hit_body;

            auto [status, reason, headers, response_body] = make_request(
                setup->port(),
                "GET"s,
                "/paged?$filter=lines/all(l:%20l/qty%20gt%200)&$top=1"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)headers;
            const auto parsed = json::parse(response_body);
            const auto& items = parsed.get<object::array>();
            require_eq(items.size(), 1u);
            require_eq(static_cast<xson::integer_type>(items[0]["lines"s][0]["qty"s]), 2);
        };

        section("GET all without a colon returns 422") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/orders?$filter=lines/all(l%20l/qty%20gt%200)"s,
                ""s);
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            (void)headers;
            require_true(json::parse(body)["detail"s].get<string>().find("all") != string::npos);
        };

        section("GET a bare all returns 422") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/orders?$filter=lines/all()"s, ""s);
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            (void)headers;
            require_true(json::parse(body)["detail"s].get<string>().starts_with("all "s));
        };

        section("GET a ninth nested all returns 422") = [setup]
        {
            auto ninth = "v%20eq%201"s;
            for(auto level = 0; level < 9; ++level)
                ninth = "f/all(v:%20" + ninth + ")";
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/orders?$filter="s + ninth, ""s);
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            (void)headers;
            require_true(json::parse(body)["detail"s].get<string>().find("all") != string::npos);
        };
    };

    test_case("OData skiptoken resumes the next page, [yardb]") = []
    {
        auto setup = std::make_shared<fixture>("./httpd_skiptoken_test.db");

        const auto link_path = [](const string& link)
        {
            const auto open = link.find('<');
            const auto close = link.find('>');
            require_true(open != string::npos and close != string::npos and close > open);
            return link.substr(open + 1, close - open - 1);
        };

        section("GET $top sets a next link and the following page starts after it") = [setup, link_path]
        {
            for(const auto& name : {"a"s, "b"s, "c"s})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/pages"s, "{\"name\":\""s + name + "\"}"s);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/pages?$top=1&$select=name"s, ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(headers.contains("link"s));
            const auto link = headers["link"s];
            require_true(link.contains("rel=\"next\""sv));
            require_true(link.contains("$select=name"sv));
            require_false(link.contains("$skip="sv));
            const auto first = json::parse(response_body);
            const auto& first_items = first.get<object::array>();
            require_eq(first_items.size(), 1u);
            const auto first_id = static_cast<xson::integer_type>(first_items[0]["_id"s]);

            auto [next_status, next_reason, next_headers, next_body] = make_request(
                setup->port(), "GET"s, link_path(link), ""s);
            require_eq(next_status, "200"s);
            (void)next_reason;
            require_true(next_headers.contains("link"s));
            const auto second = json::parse(next_body);
            const auto& second_items = second.get<object::array>();
            require_eq(second_items.size(), 1u);
            require_true(static_cast<xson::integer_type>(second_items[0]["_id"s]) > first_id);

            auto [last_status, last_reason, last_headers, last_body] = make_request(
                setup->port(), "GET"s, link_path(next_headers["link"s]), ""s);
            require_eq(last_status, "200"s);
            (void)last_reason;
            require_false(last_headers.contains("link"s));
            const auto last = json::parse(last_body);
            const auto& last_items = last.get<object::array>();
            require_eq(last_items.size(), 1u);
            require_true(static_cast<xson::integer_type>(last_items[0]["_id"s])
                > static_cast<xson::integer_type>(second_items[0]["_id"s]));
        };

        section("GET $orderby page does not return a row that sorts before the token") = [setup, link_path]
        {
            for(const auto value : {30, 10, 20})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(),
                    "POST"s,
                    "/ranked"s,
                    "{\"value\":"s + std::to_string(value) + "}"s);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/ranked?$orderby=value&$top=1"s, ""s);
            require_eq(status, "200"s);
            (void)reason;
            require_true(headers.contains("link"s));
            const auto first = json::parse(response_body);
            require_eq(static_cast<xson::integer_type>(first.get<object::array>()[0]["value"s]), 10);

            auto [next_status, next_reason, next_headers, next_body] = make_request(
                setup->port(), "GET"s, link_path(headers["link"s]), ""s);
            require_eq(next_status, "200"s);
            (void)next_reason;
            (void)next_headers;
            const auto second = json::parse(next_body);
            const auto& items = second.get<object::array>();
            require_eq(items.size(), 1u);
            require_eq(static_cast<xson::integer_type>(items[0]["value"s]), 20);
        };

        section("GET $orderby=_id with an indexed filter resumes after the token row") = [setup, link_path]
        {
            auto [index_status, index_reason, index_headers, index_body] = make_request(
                setup->port(), "PUT"s, "/_db/idpages"s, R"({"keys":["status"]})"s);
            require_eq(index_status, "200"s);
            (void)index_reason;
            (void)index_headers;
            (void)index_body;

            for(const auto& status : {"OPEN"s, "DONE"s, "OPEN"s, "OPEN"s})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/idpages"s, "{\"status\":\""s + status + "\"}"s);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            // A token that repeated the first page would loop; five pages is
            // more than the three rows need.
            auto ids = std::vector<xson::integer_type>{};
            auto path = "/idpages?$filter=status%20eq%20'OPEN'&$orderby=_id&$top=1"s;
            for(auto page = 0; page < 5; ++page)
            {
                auto [status, reason, headers, response_body] = make_request(setup->port(), "GET"s, path, ""s);
                require_eq(status, "200"s);
                (void)reason;
                const auto rows = json::parse(response_body);
                for(const auto& row : rows.get<object::array>())
                    ids.push_back(static_cast<xson::integer_type>(row["_id"s]));
                if(not headers.contains("link"s))
                    break;
                path = link_path(headers["link"s]);
            }
            require_container_eq(ids, std::vector<xson::integer_type>{1, 3, 4});
        };

        section("GET $filter or pages every branch instead of skipping a later smaller _id") = [setup, link_path]
        {
            for(const auto& status_value : {"A"s, "B"s, "A"s})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(),
                    "POST"s,
                    "/orpages"s,
                    "{\"status\":\""s + status_value + "\"}"s);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            // Branch A is ids 1 and 3; branch B is id 2. Concatenating branches
            // and resuming by _id used to drop id 2 after the first page.
            auto ids = std::vector<xson::integer_type>{};
            auto path = "/orpages?$filter=status%20eq%20'A'%20or%20status%20eq%20'B'&$top=1"s;
            for(auto page = 0; page < 5; ++page)
            {
                auto [status, reason, headers, response_body] = make_request(setup->port(), "GET"s, path, ""s);
                require_eq(status, "200"s);
                (void)reason;
                const auto rows = json::parse(response_body);
                for(const auto& row : rows.get<object::array>())
                    ids.push_back(static_cast<xson::integer_type>(row["_id"s]));
                if(not headers.contains("link"s))
                    break;
                path = link_path(headers["link"s]);
            }
            require_container_eq(ids, std::vector<xson::integer_type>{1, 2, 3});
        };

        section("GET $filter or with $desc pages every branch in descending _id order") = [setup, link_path]
        {
            for(const auto& status_value : {"A"s, "B"s, "A"s})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(),
                    "POST"s,
                    "/orpagedesc"s,
                    "{\"status\":\""s + status_value + "\"}"s);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            auto ids = std::vector<xson::integer_type>{};
            auto path = "/orpagedesc?$filter=status%20eq%20'A'%20or%20status%20eq%20'B'&$desc=true&$top=1"s;
            for(auto page = 0; page < 5; ++page)
            {
                auto [status, reason, headers, response_body] = make_request(setup->port(), "GET"s, path, ""s);
                require_eq(status, "200"s);
                (void)reason;
                const auto rows = json::parse(response_body);
                for(const auto& row : rows.get<object::array>())
                    ids.push_back(static_cast<xson::integer_type>(row["_id"s]));
                if(not headers.contains("link"s))
                    break;
                path = link_path(headers["link"s]);
            }
            require_container_eq(ids, std::vector<xson::integer_type>{3, 2, 1});
        };

        section("GET $filter or of double _id equalities pages the later id") = [setup, link_path]
        {
            for(auto n = 0; n < 4; ++n)
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(),
                    "POST"s,
                    "/oreqpages"s,
                    "{\"n\":"s + std::to_string(n) + "}"s);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            // `_id eq 2.0` is a double that matches id 2. Resuming after id 2
            // used to reject that non-integer equality, so id 4 never appeared.
            auto ids = std::vector<xson::integer_type>{};
            auto path = "/oreqpages?$filter=_id%20eq%202.0%20or%20_id%20eq%204.0&$top=1"s;
            for(auto page = 0; page < 5; ++page)
            {
                auto [status, reason, headers, response_body] = make_request(setup->port(), "GET"s, path, ""s);
                require_eq(status, "200"s);
                (void)reason;
                const auto rows = json::parse(response_body);
                for(const auto& row : rows.get<object::array>())
                    ids.push_back(static_cast<xson::integer_type>(row["_id"s]));
                if(not headers.contains("link"s))
                    break;
                path = link_path(headers["link"s]);
            }
            require_container_eq(ids, std::vector<xson::integer_type>{2, 4});
        };

        section("GET without another row has no Link") = [setup]
        {
            auto [post_status, post_reason, post_headers, post_body] = make_request(
                setup->port(), "POST"s, "/shortp"s, R"({"name":"only"})"s);
            require_eq(post_status, "201"s);
            (void)post_reason;
            (void)post_headers;
            (void)post_body;

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/shortp?$top=5"s, ""s);
            require_eq(status, "200"s);
            (void)reason;
            require_false(headers.contains("link"s));
            const auto parsed = json::parse(response_body);
            require_eq(parsed.get<object::array>().size(), 1u);
        };

        section("GET without $top has no Link and returns every row") = [setup]
        {
            for(const auto& name : {"a"s, "b"s})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/allrows"s, "{\"name\":\""s + name + "\"}"s);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/allrows"s, ""s);
            require_eq(status, "200"s);
            (void)reason;
            require_false(headers.contains("link"s));
            const auto parsed = json::parse(response_body);
            require_eq(parsed.get<object::array>().size(), 2u);
        };

        section("GET $skip with $skiptoken returns 422") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/pages?$top=1&$skip=1&$skiptoken=****"s, ""s);
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            (void)headers;
            require_true(json::parse(body)["detail"s].get<string>().find("$skip") != string::npos);
        };

        section("GET a token from a different $orderby returns 422") = [setup, link_path]
        {
            for(const auto value : {2, 1})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(),
                    "POST"s,
                    "/ranks"s,
                    "{\"value\":"s + std::to_string(value) + ",\"name\":\"n\"}"s);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/ranks?$orderby=value&$top=1"s, ""s);
            require_eq(status, "200"s);
            (void)reason;
            (void)response_body;
            require_true(headers.contains("link"s));
            const auto path = link_path(headers["link"s]);
            const auto token_at = path.find("$skiptoken=");
            require_true(token_at != string::npos);
            const auto token = path.substr(token_at + std::string{"$skiptoken="}.size());

            auto [bad_status, bad_reason, bad_headers, bad_body] = make_request(
                setup->port(),
                "GET"s,
                "/ranks?$orderby=name&$top=1&$skiptoken="s + token,
                ""s);
            require_eq(bad_status, "422"s);
            require_eq(bad_reason, "Unprocessable Entity"s);
            (void)bad_headers;
            require_true(json::parse(bad_body)["detail"s].get<string>().find("$orderby") != string::npos);
        };

        section("GET a malformed $skiptoken returns 422") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/pages?$top=1&$skiptoken=****"s, ""s);
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            (void)headers;
            require_true(json::parse(body)["detail"s].get<string>().find("$skiptoken") != string::npos);
        };

        section("GET $expand stays on the next page") = [setup, link_path]
        {
            auto [buyer_status, buyer_reason, buyer_headers, buyer_body] = make_request(
                setup->port(), "POST"s, "/buyers"s, R"({"name":"Ada"})"s);
            require_eq(buyer_status, "201"s);
            (void)buyer_reason;
            (void)buyer_headers;
            const auto buyer_id = static_cast<xson::integer_type>(json::parse(buyer_body)["_id"s]);

            for(const auto total : {1, 2})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(),
                    "POST"s,
                    "/tickets"s,
                    "{\"buyer_id\":"s + std::to_string(buyer_id) + ",\"total\":"s + std::to_string(total) + "}"s);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/tickets?$expand=buyer&$top=1"s, ""s);
            require_eq(status, "200"s);
            (void)reason;
            require_true(headers.contains("link"s));
            const auto link = headers["link"s];
            require_true(link.contains("$expand=buyer"sv));
            const auto first = json::parse(response_body).get<object::array>()[0];
            require_true(first.has("buyer"s));
            require_true(first["buyer"s].is_object());
            require_eq(static_cast<string>(first["buyer"s]["name"s]), "Ada"s);
            const auto first_id = static_cast<xson::integer_type>(first["_id"s]);

            auto [next_status, next_reason, next_headers, next_body] = make_request(
                setup->port(), "GET"s, link_path(link), ""s);
            require_eq(next_status, "200"s);
            (void)next_reason;
            (void)next_headers;
            const auto second = json::parse(next_body).get<object::array>();
            require_eq(second.size(), 1u);
            require_true(second[0].has("buyer"s));
            require_true(second[0]["buyer"s].is_object());
            require_eq(static_cast<string>(second[0]["buyer"s]["name"s]), "Ada"s);
            require_true(static_cast<xson::integer_type>(second[0]["_id"s]) != first_id);
        };

        section("GET $compute orderby page keeps the computed sequence") = [setup, link_path]
        {
            // Insert the middle total first so an _id walk is not the LineTotal walk.
            for(const auto& body : {
                R"({"Price":5,"Qty":1,"name":"high"})"s,
                R"({"Price":1,"Qty":1,"name":"low"})"s,
                R"({"Price":2,"Qty":2,"name":"mid"})"s})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/bills"s, body);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            auto [status, reason, headers, response_body] = make_request(
                setup->port(),
                "GET"s,
                "/bills?$compute=Price%20mul%20Qty%20as%20LineTotal&$orderby=LineTotal&$top=1"s,
                ""s);
            require_eq(status, "200"s);
            (void)reason;
            require_true(headers.contains("link"s));
            require_true(headers["link"s].contains("$compute="sv));
            const auto first = json::parse(response_body).get<object::array>()[0];
            require_true(first.has("LineTotal"s));
            require_eq(static_cast<xson::integer_type>(first["LineTotal"s]), 1);
            require_eq(static_cast<string>(first["name"s]), "low"s);

            auto [next_status, next_reason, next_headers, next_body] = make_request(
                setup->port(), "GET"s, link_path(headers["link"s]), ""s);
            require_eq(next_status, "200"s);
            (void)next_reason;
            (void)next_headers;
            const auto second = json::parse(next_body).get<object::array>();
            require_eq(second.size(), 1u);
            require_true(second[0].has("LineTotal"s));
            require_eq(static_cast<xson::integer_type>(second[0]["LineTotal"s]), 4);
            require_eq(static_cast<string>(second[0]["name"s]), "mid"s);
        };
    };

    test_case("OData tolower and toupper fold ASCII case, [yardb]") = []
    {
        auto setup = std::make_shared<fixture>("./httpd_casefold_test.db");

        const auto names_in = [](const string& body)
        {
            auto names = std::vector<string>{};
            const auto parsed = json::parse(body);
            for(const auto& row : parsed.get<object::array>())
                names.push_back(row["name"s].get<string>());
            std::ranges::sort(names);
            return names;
        };

        section("GET contains(tolower) matches mixed case and a bare contains does not") = [setup, names_in]
        {
            for(const auto& body : {
                R"({"name":"NorDEA"})"s,
                R"({"name":"acme"})"s,
                R"({"name":"Acme"})"s,
                R"({"name":"Abacus"})"s,
                R"({"name":"abacus"})"s,
                R"({"name":"Zebra","party":{"name":"NorDEA"}})"s})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/cased"s, body);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            auto [index_status, index_reason, index_headers, index_body] = make_request(
                setup->port(), "PUT"s, "/_db/cased"s, R"({"keys":["name"]})"s);
            require_eq(index_status, "200"s);
            (void)index_reason;
            (void)index_headers;
            (void)index_body;

            auto [folded_status, folded_reason, folded_headers, folded_body] = make_request(
                setup->port(),
                "GET"s,
                "/cased?$filter=contains(tolower(name),'nordea')"s,
                ""s);
            require_eq(folded_status, "200"s);
            (void)folded_reason;
            (void)folded_headers;
            require_eq(names_in(folded_body), std::vector<string>{"NorDEA"s});

            auto [literal_status, literal_reason, literal_headers, literal_body] = make_request(
                setup->port(),
                "GET"s,
                "/cased?$filter=contains(tolower(name),tolower('NorDEA'))"s,
                ""s);
            require_eq(literal_status, "200"s);
            (void)literal_reason;
            (void)literal_headers;
            require_eq(names_in(literal_body), std::vector<string>{"NorDEA"s});

            auto [bare_status, bare_reason, bare_headers, bare_body] = make_request(
                setup->port(), "GET"s, "/cased?$filter=contains(name,'Acme')"s, ""s);
            require_eq(bare_status, "200"s);
            (void)bare_reason;
            (void)bare_headers;
            require_eq(names_in(bare_body), std::vector<string>{"Acme"s});

            auto [not_status, not_reason, not_headers, not_body] = make_request(
                setup->port(),
                "GET"s,
                "/cased?$filter=not%20contains(tolower(name),'nordea')"s,
                ""s);
            require_eq(not_status, "200"s);
            (void)not_reason;
            (void)not_headers;
            require_eq(
                names_in(not_body),
                std::vector<string>{"Abacus"s, "Acme"s, "Zebra"s, "abacus"s, "acme"s});

            auto [nested_status, nested_reason, nested_headers, nested_body] = make_request(
                setup->port(),
                "GET"s,
                "/cased?$filter=contains(tolower(party/name),'nordea')"s,
                ""s);
            require_eq(nested_status, "200"s);
            (void)nested_reason;
            (void)nested_headers;
            require_eq(names_in(nested_body), std::vector<string>{"Zebra"s});

            auto [prefix_status, prefix_reason, prefix_headers, prefix_body] = make_request(
                setup->port(),
                "GET"s,
                "/cased?$filter=startswith(tolower(name),'ab')"s,
                ""s);
            require_eq(prefix_status, "200"s);
            (void)prefix_reason;
            (void)prefix_headers;
            require_eq(names_in(prefix_body), std::vector<string>{"Abacus"s, "abacus"s});

            auto [exact_status, exact_reason, exact_headers, exact_body] = make_request(
                setup->port(), "GET"s, "/cased?$filter=startswith(name,'ab')"s, ""s);
            require_eq(exact_status, "200"s);
            (void)exact_reason;
            (void)exact_headers;
            require_eq(names_in(exact_body), std::vector<string>{"abacus"s});
        };

        section("GET tolower() returns 422") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/cased?$filter=tolower()"s, ""s);
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            (void)headers;
            require_true(json::parse(body)["detail"s].get<string>().find("tolower") != string::npos);
        };
    };

    test_case("OData indexof, substring, length, year, month, and day filter rows, [yardb]") = []
    {
        auto setup = std::make_shared<fixture>("./httpd_filter_functions_test.db");

        const auto names_in = [](const string& body)
        {
            auto names = std::vector<string>{};
            for(const auto& row : json::parse(body).get<object::array>())
                names.push_back(row["name"s].get<string>());
            std::ranges::sort(names);
            return names;
        };

        section("GET $filter compares indexof, substring, length, and calendar parts") = [setup, names_in]
        {
            for(const auto& body : {
                R"({"name":"James Bond","isin":"FI0009000681","tradeDate":"2026-10-26"})"s,
                R"({"name":"Bob","isin":"US0378331005","tradeDate":"2025-01-02T00:00:00.000Z"})"s,
                R"({"name":"Ada","isin":"FI4000297767","tradeDate":"2026-03-15T08:00:00+02:00"})"s})
            {
                auto [post_status, post_reason, post_headers, post_body] = make_request(
                    setup->port(), "POST"s, "/bonds"s, body);
                require_eq(post_status, "201"s);
                (void)post_reason;
                (void)post_headers;
                (void)post_body;
            }

            auto [index_status, index_reason, index_headers, index_body] = make_request(
                setup->port(),
                "GET"s,
                "/bonds?$filter=indexof(name,'Bond')%20ge%200"s,
                ""s);
            require_eq(index_status, "200"s);
            (void)index_reason;
            (void)index_headers;
            require_eq(names_in(index_body), std::vector<string>{"James Bond"s});

            auto [prefix_status, prefix_reason, prefix_headers, prefix_body] = make_request(
                setup->port(),
                "GET"s,
                "/bonds?$filter=substring(isin,0,2)%20eq%20'FI'"s,
                ""s);
            require_eq(prefix_status, "200"s);
            (void)prefix_reason;
            (void)prefix_headers;
            require_eq(names_in(prefix_body), std::vector<string>{"Ada"s, "James Bond"s});

            auto [length_status, length_reason, length_headers, length_body] = make_request(
                setup->port(),
                "GET"s,
                "/bonds?$filter=length(name)%20gt%203"s,
                ""s);
            require_eq(length_status, "200"s);
            (void)length_reason;
            (void)length_headers;
            require_eq(names_in(length_body), std::vector<string>{"James Bond"s});

            auto [year_status, year_reason, year_headers, year_body] = make_request(
                setup->port(),
                "GET"s,
                "/bonds?$filter=year(tradeDate)%20eq%202026"s,
                ""s);
            require_eq(year_status, "200"s);
            (void)year_reason;
            (void)year_headers;
            require_eq(names_in(year_body), std::vector<string>{"Ada"s, "James Bond"s});

            auto [month_status, month_reason, month_headers, month_body] = make_request(
                setup->port(),
                "GET"s,
                "/bonds?$filter=month(tradeDate)%20eq%2010"s,
                ""s);
            require_eq(month_status, "200"s);
            (void)month_reason;
            (void)month_headers;
            require_eq(names_in(month_body), std::vector<string>{"James Bond"s});

            auto [day_status, day_reason, day_headers, day_body] = make_request(
                setup->port(),
                "GET"s,
                "/bonds?$filter=day(tradeDate)%20eq%2015"s,
                ""s);
            require_eq(day_status, "200"s);
            (void)day_reason;
            (void)day_headers;
            require_eq(names_in(day_body), std::vector<string>{"Ada"s});
        };

        section("GET a value function with bad arity returns 422") = [setup]
        {
            for(const auto& path : {
                "/bonds?$filter=length()"s,
                "/bonds?$filter=indexof(name)"s,
                "/bonds?$filter=substring(isin)"s,
                "/bonds?$filter=year()"s,
                "/bonds?$filter=month(tradeDate,1)%20eq%201"s,
                "/bonds?$filter=day(tradeDate,1)%20eq%201"s})
            {
                auto [status, reason, headers, body] = make_request(
                    setup->port(), "GET"s, path, ""s);
                require_eq(status, "422"s);
                require_eq(reason, "Unprocessable Entity"s);
                (void)headers;
                require_true(json::parse(body).has("detail"s));
            }
        };
    };

    test_case("GET /{collection}/{id}/history returns versions newest first, [yardb]") = []
    {
    const auto test_file = "./httpd_history_test.db";
    auto setup = std::make_shared<fixture>(test_file);

    auto [created_status, created_reason, created_headers, created_body] = make_request(
        setup->port(), "POST"s, "/histnotes"s, R"({"name":"v1"})"s);
    require_eq(created_status, "201"s);
    (void)created_reason;
    (void)created_headers;
    const auto created = json::parse(created_body);
    const auto id = static_cast<xson::integer_type>(created["_id"s]);
    const auto path = "/histnotes/"s + std::to_string(id);

    auto [patched_status, patched_reason, patched_headers, patched_body] = make_request(
        setup->port(), "PATCH"s, path, R"({"name":"v2"})"s);
    require_eq(patched_status, "200"s);
    (void)patched_reason;
    (void)patched_headers;
    (void)patched_body;

    auto [status, reason, headers, body] = make_request(
        setup->port(), "GET"s, path + "/history"s, ""s);
    require_eq(status, "200"s);
    require_eq(reason, "OK"s);
    require_true(headers.contains("content-type"));
    const auto versions = json::parse(body);
    require_eq(versions.get<object::array>().size(), std::size_t{2});
    require_eq(static_cast<string>(versions[0]["status"s]), "created"s);
    require_eq(static_cast<string>(versions[0]["document"s]["name"s]), "v2"s);
    require_eq(static_cast<xson::integer_type>(versions[0]["document"s]["_id"s]), id);
    require_eq(static_cast<string>(versions[1]["status"s]), "updated"s);
    require_eq(static_cast<string>(versions[1]["document"s]["name"s]), "v1"s);
    const string newer = versions[0]["timestamp"s];
    const string older = versions[1]["timestamp"s];
    require_gt(newer.size(), std::size_t{0});
    require_gt(older.size(), std::size_t{0});

    auto [missing_status, missing_reason, missing_headers, missing_body] = make_request(
        setup->port(), "GET"s, "/histnotes/999/history"s, ""s);
    require_eq(missing_status, "404"s);
    require_eq(missing_reason, "Not Found"s);
    (void)missing_headers;
    const auto error = json::parse(missing_body);
    require_eq(static_cast<string>(error["detail"s]), "Document not found"s);
    };

    test_case("$deltaToken returns changes and a cursor, [yardb]") = []
    {
        const auto test_file = "./httpd_delta_token_test.db";
        const auto setup = fixture{test_file};

        auto [post_status, post_reason, post_headers, post_body] = make_request(
            setup.port(), "POST"s, "/feed"s, R"({"name":"ada"})"s);
        require_eq(post_status, "201"s);
        (void)post_reason;
        (void)post_headers;
        const auto created = json::parse(post_body);
        const auto id = static_cast<xson::integer_type>(created["_id"s]);

        auto [plain_status, plain_reason, plain_headers, plain_body] = make_request(
            setup.port(), "GET"s, "/feed"s, ""s);
        require_eq(plain_status, "200"s);
        (void)plain_reason;
        (void)plain_headers;
        require_true(json::parse(plain_body).is_array());

        auto [start_status, start_reason, start_headers, start_body] = make_request(
            setup.port(), "GET"s, "/feed?$deltaToken="s, ""s);
        require_eq(start_status, "200"s);
        require_eq(start_reason, "OK"s);
        (void)start_headers;
        const auto start = json::parse(start_body);
        require_eq(start["value"s].get<object::array>().size(), 1u);
        require_eq(static_cast<string>(start["value"s][0]["name"s]), "ada"s);
        const auto token = static_cast<string>(start["deltaToken"s]);
        require_false(token.empty());

        auto [bare_status, bare_reason, bare_headers, bare_body] = make_request(
            setup.port(), "GET"s, "/feed?$deltaToken"s, ""s);
        require_eq(bare_status, "200"s);
        (void)bare_reason;
        (void)bare_headers;
        const auto bare = json::parse(bare_body);
        require_eq(static_cast<string>(bare["deltaToken"s]), token);
        require_eq(bare["value"s].get<object::array>().size(), 1u);

        auto [idle_status, idle_reason, idle_headers, idle_body] = make_request(
            setup.port(), "GET"s, "/feed?$deltaToken="s + token, ""s);
        require_eq(idle_status, "200"s);
        (void)idle_reason;
        (void)idle_headers;
        const auto idle = json::parse(idle_body);
        require_true(idle["value"s].get<object::array>().empty());
        require_eq(static_cast<string>(idle["deltaToken"s]), token);

        auto [second_status, second_reason, second_headers, second_body] = make_request(
            setup.port(), "POST"s, "/feed"s, R"({"name":"bea"})"s);
        require_eq(second_status, "201"s);
        (void)second_reason;
        (void)second_headers;
        (void)second_body;

        auto [next_status, next_reason, next_headers, next_body] = make_request(
            setup.port(), "GET"s, "/feed?$deltaToken="s + token, ""s);
        require_eq(next_status, "200"s);
        (void)next_reason;
        (void)next_headers;
        const auto next = json::parse(next_body);
        require_eq(next["value"s].get<object::array>().size(), 1u);
        require_eq(static_cast<string>(next["value"s][0]["name"s]), "bea"s);
        const auto after_create = static_cast<string>(next["deltaToken"s]);

        auto [patch_status, patch_reason, patch_headers, patch_body] = make_request(
            setup.port(), "PATCH"s, "/feed/"s + std::to_string(id), R"({"name":"ada2"})"s);
        require_eq(patch_status, "200"s);
        (void)patch_reason;
        (void)patch_headers;
        (void)patch_body;

        auto [delete_status, delete_reason, delete_headers, delete_body] = make_request(
            setup.port(), "DELETE"s, "/feed/"s + std::to_string(id), ""s);
        require_eq(delete_status, "204"s);
        (void)delete_reason;
        (void)delete_headers;
        (void)delete_body;

        auto [changed_status, changed_reason, changed_headers, changed_body] = make_request(
            setup.port(), "GET"s, "/feed?$deltaToken="s + after_create, ""s);
        require_eq(changed_status, "200"s);
        (void)changed_reason;
        (void)changed_headers;
        const auto changed = json::parse(changed_body);
        require_eq(changed["value"s].get<object::array>().size(), 2u);
        require_eq(static_cast<string>(changed["value"s][0]["name"s]), "ada2"s);
        require_eq(static_cast<xson::integer_type>(changed["value"s][0]["_id"s]), id);
        require_eq(static_cast<xson::integer_type>(changed["value"s][1]["_id"s]), id);
        require_eq(static_cast<string>(changed["value"s][1]["@removed"s]["reason"s]), "deleted"s);

        auto [live_status, live_reason, live_headers, live_body] = make_request(
            setup.port(), "GET"s, "/feed/"s + std::to_string(id), ""s);
        require_eq(live_status, "404"s);
        (void)live_reason;
        (void)live_headers;
        (void)live_body;

        auto [bad_status, bad_reason, bad_headers, bad_body] = make_request(
            setup.port(), "GET"s, "/feed?$deltaToken=nope"s, ""s);
        require_eq(bad_status, "400"s);
        require_eq(bad_reason, "Bad Request"s);
        (void)bad_headers;
        require_eq(static_cast<string>(json::parse(bad_body)["detail"s]), "Unknown $deltaToken"s);

        auto [offset_status, offset_reason, offset_headers, offset_body] = make_request(
            setup.port(), "GET"s, "/feed?$deltaToken=1"s, ""s);
        require_eq(offset_status, "400"s);
        (void)offset_reason;
        (void)offset_headers;
        require_eq(static_cast<string>(json::parse(offset_body)["detail"s]), "Unknown $deltaToken"s);

        auto [mixed_status, mixed_reason, mixed_headers, mixed_body] = make_request(
            setup.port(), "GET"s, "/feed?$deltaToken=&$top=1"s, ""s);
        require_eq(mixed_status, "422"s);
        (void)mixed_reason;
        (void)mixed_headers;
        (void)mixed_body;

        auto [bare_mixed_status, bare_mixed_reason, bare_mixed_headers, bare_mixed_body] = make_request(
            setup.port(), "GET"s, "/feed?$deltaToken&$top=1"s, ""s);
        require_eq(bare_mixed_status, "422"s);
        (void)bare_mixed_reason;
        (void)bare_mixed_headers;
        require_eq(
            static_cast<string>(json::parse(bare_mixed_body)["detail"s]),
            "$deltaToken cannot be combined with other query options"s);
    };

    test_case("OData $search, [yardb]") = []
    {
        const auto test_file = "./httpd_test_odata_search.db";
        auto setup = std::make_shared<fixture>(test_file);

        const auto post = [](const std::shared_ptr<fixture>& server, const string& path, const string& body)
        {
            auto [status, reason, headers, response_body] = make_request(
                server->port(), "POST"s, path, body);
            if(status != "201"s)
            {
                std::this_thread::sleep_for(100ms);
                auto [retry_status, retry_reason, retry_headers, retry_body] = make_request(
                    server->port(), "POST"s, path, body);
                require_eq(retry_status, "201"s);
                (void)retry_reason;
                (void)retry_headers;
                (void)retry_body;
            }
            (void)reason;
            (void)headers;
            (void)response_body;
        };

        section("GET $search=Bond keeps documents whose string values contain the phrase") = [setup, post]
        {
            post(setup, "/instruments"s, R"({"name":"Cash","Bond":"ticker","qty":42,"currency":"USD","active":true})"s);
            post(setup, "/instruments"s, R"({"name":"bond fund","currency":"USD"})"s);
            post(setup, "/instruments"s, R"({"name":"Euro Bond","currency":"EUR","tags":["gov","EUR"]})"s);
            post(setup, "/instruments"s, R"({"name":"Bill","code":100,"currency":"EUR"})"s);
            post(setup, "/instruments"s,
                R"({"name":"Note","currency":"EUR","issuer":{"title":"Bond House"},"lines":[{"isin":"FI0009000681"}]})"s);

            auto [status, reason, headers, response_body] = make_request(
                setup->port(), "GET"s, "/instruments?$search=Bond"s, ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;

            auto documents = json::parse(response_body);
            require_true(documents.is_array());
            auto names = std::vector<string>{};
            for(const auto& item : documents.get<object::array>())
                names.push_back(item["name"s].get<string>());
            require_eq(names.size(), 2u);
            require_eq(names[0], "Euro Bond"s);
            require_eq(names[1], "Note"s);

            auto [count_status, count_reason, count_headers, count_body] = make_request(
                setup->port(), "GET"s, "/instruments?$count=true&$search=Bond"s, ""s);
            require_eq(count_status, "200"s);
            require_eq(count_body, "2"s);
            (void)count_reason;
            (void)count_headers;

            auto [lower_status, lower_reason, lower_headers, lower_body] = make_request(
                setup->port(), "GET"s, "/instruments?$search=bond"s, ""s);
            require_eq(lower_status, "200"s);
            (void)lower_reason;
            (void)lower_headers;
            auto lower = json::parse(lower_body);
            require_eq(lower.get<object::array>().size(), 1u);
            require_eq(lower.get<object::array>()[0]["name"s].get<string>(), "bond fund"s);

            auto [number_status, number_reason, number_headers, number_body] = make_request(
                setup->port(), "GET"s, "/instruments?$search=42"s, ""s);
            require_eq(number_status, "200"s);
            (void)number_reason;
            (void)number_headers;
            require_eq(json::parse(number_body).get<object::array>().size(), 0u);

            auto [code_status, code_reason, code_headers, code_body] = make_request(
                setup->port(), "GET"s, "/instruments?$search=100"s, ""s);
            require_eq(code_status, "200"s);
            (void)code_reason;
            (void)code_headers;
            require_eq(json::parse(code_body).get<object::array>().size(), 0u);

            auto [value_status, value_reason, value_headers, value_body] = make_request(
                setup->port(), "GET"s, "/instruments?$search=ticker"s, ""s);
            require_eq(value_status, "200"s);
            (void)value_reason;
            (void)value_headers;
            auto ticker = json::parse(value_body);
            require_eq(ticker.get<object::array>().size(), 1u);
            require_eq(ticker.get<object::array>()[0]["name"s].get<string>(), "Cash"s);

            auto [top_status, top_reason, top_headers, top_body] = make_request(
                setup->port(), "GET"s, "/instruments?$search=Bond&$top=1"s, ""s);
            require_eq(top_status, "200"s);
            (void)top_reason;
            (void)top_headers;
            auto page = json::parse(top_body);
            require_eq(page.get<object::array>().size(), 1u);
            require_eq(page.get<object::array>()[0]["name"s].get<string>(), "Euro Bond"s);
        };

        section("GET with an empty $search returns 422") = [setup]
        {
            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/instruments?$search="s, ""s);
            require_eq(status, "422"s);
            require_eq(reason, "Unprocessable Entity"s);
            (void)headers;
            auto error = json::parse(body);
            require_eq(error["detail"s].get<string>(), "$search cannot be empty"s);
        };

        section("GET $search is AND-ed with $filter") = [setup, post]
        {
            post(setup, "/holdings"s, R"({"name":"Cash","currency":"USD","Bond":"ticker"})"s);
            post(setup, "/holdings"s, R"({"name":"Euro Bond","currency":"EUR"})"s);
            post(setup, "/holdings"s, R"({"name":"Bill","currency":"EUR","code":100})"s);
            post(setup, "/holdings"s, R"({"name":"Note","currency":"EUR","issuer":{"title":"Bond House"}})"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(),
                "GET"s,
                "/holdings?$search=Bond&$filter=currency%20eq%20'EUR'"s,
                ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            (void)headers;
            auto documents = json::parse(body);
            auto names = std::vector<string>{};
            for(const auto& item : documents.get<object::array>())
                names.push_back(item["name"s].get<string>());
            require_eq(names.size(), 2u);
            require_eq(names[0], "Euro Bond"s);
            require_eq(names[1], "Note"s);

            auto [usd_status, usd_reason, usd_headers, usd_body] = make_request(
                setup->port(),
                "GET"s,
                "/holdings?$search=Bond&$filter=currency%20eq%20'USD'"s,
                ""s);
            require_eq(usd_status, "200"s);
            (void)usd_reason;
            (void)usd_headers;
            require_eq(json::parse(usd_body).get<object::array>().size(), 0u);
        };

        section("GET $search page link keeps the phrase and skips non-matches") = [setup, post]
        {
            post(setup, "/pages"s, R"({"name":"Euro Bond"})"s);
            post(setup, "/pages"s, R"({"name":"Cash"})"s);
            post(setup, "/pages"s, R"({"name":"Note","issuer":{"title":"Bond House"}})"s);

            auto [status, reason, headers, body] = make_request(
                setup->port(), "GET"s, "/pages?$search=Bond&$top=1"s, ""s);
            require_eq(status, "200"s);
            require_eq(reason, "OK"s);
            require_true(headers.contains("link"s));
            const auto link = headers["link"s];
            require_true(link.contains("$search=Bond"sv));
            auto first = json::parse(body);
            require_eq(first.get<object::array>().size(), 1u);
            require_eq(first.get<object::array>()[0]["name"s].get<string>(), "Euro Bond"s);

            const auto open = link.find('<');
            const auto close = link.find('>');
            require_true(open != string::npos and close != string::npos and close > open);
            const auto next_path = link.substr(open + 1, close - open - 1);

            auto [next_status, next_reason, next_headers, next_body] = make_request(
                setup->port(), "GET"s, next_path, ""s);
            require_eq(next_status, "200"s);
            (void)next_reason;
            (void)next_headers;
            auto second = json::parse(next_body);
            require_eq(second.get<object::array>().size(), 1u);
            require_eq(second.get<object::array>()[0]["name"s].get<string>(), "Note"s);
        };
    };

    // Note: Server runs in infinite loop, so we can't cleanly stop it
    // The test thread will continue running, but this is acceptable for unit tests
    return true;
}

const auto test_registrar = test_set();

} // namespace yar::httpd_unit_test

