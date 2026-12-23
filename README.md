# YarDB - Yet Another RESTful Database

A document-oriented database with a RESTful Web API, implemented in C++23. YarDB is mainly targeted as a persistence layer for microservices; it can be used elsewhere, but that is the design sweet spot.

**Project Structure**: This project follows [P1204R0: Canonical Project Structure](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2018/p1204r0.html) guidelines for C++ projects.

## Intended use

YarDB is mainly targeted at microservice persistence. Microservices usually own one dataset (or a few related collections), so a small deployment with parallel, fault-tolerant instances is typically enough:

- **Primary fit**: one service owns its data in its own YarDB deployment; other services get their own
- **Per-service aim**: several `yardb` instances for the same microservice (throughput and failover)
- **Weaker fit**: a single shared store for many unrelated domains (classic monolith / multi-tenant enterprise DB). That is not the main target; prefer separate deployments when domains are independent

Today each open database file still has a single writer (exclusive `.pid` lock). Parallelism and fault tolerance across instances for one service remain the intended direction; see the [deployment guide](docs/deployment.md) for the current model and gaps.

## Overview

YarDB is a C++23 application that implements:

- **Document storage**: FSON-encoded binary storage (FAST-encoded with minimal metadata)
- **JSON over HTTP**: JSON-encoded objects over HTTP with content negotiation
- **CRUD**: Full Create, Read, Update, Delete operations via REST endpoints
- **REST status codes and errors**: HTTP/1.1 status codes, structured errors, and standard response headers
- **OData Querying**:
  - Query options: `$top`, `$skip`, `$orderby`, `$filter`, `$search`, `$select`, `$count`, `$expand`, `$deltaToken`
  - `$filter` operators and functions: `eq`, `ne`, `gt`, `ge`, `lt`, `le`, `not`, `and`, `or`, `in`, `any`, `all`, `startswith`, `contains`, `endswith`, `tolower`, `toupper`, `indexof`, `substring`, `length`, `year`, `month`, `day`
  - `$search`: case-sensitive `contains` of string values at any depth; keys are not searched; AND with `$filter`; empty is 422
  - `$expand`: `{singular}_id` → related `_id`, else `{singular}_{UniqueKey}` such as `instrument_isin` when that key is unique; `$expand=instrument($select=symbol)` keeps those nested properties plus `_id`
  - `$deltaToken`: append-only delete records; the token is a file offset
  - Checklist: [docs/odata.md](docs/odata.md)
- **ETag, conditional requests, and Last-Modified**: Resource versioning with ETag headers for efficient caching and optimistic concurrency control; complete support for `If-Match`, `If-None-Match`, `If-Modified-Since`, and `If-Unmodified-Since` headers; timestamp-based conditional requests for cache validation
- **MCP server**: Native HTTP+SSE on `yardb` (`GET /_sse`, via `http::mcp` in net4cpp), with Python scripts `tools/yardb_mcp*.py` as reference

## Features

### REST API
- ✅ Proper HTTP status codes (200, 201, 204, 304, 400, 404, 409, 412, 413, 415, 422, 500)
- ✅ HTTP errors as [RFC 9457](https://www.rfc-editor.org/rfc/rfc9457.html) problem details (`application/problem+json`)
- ✅ Conditional requests (ETag and Last-Modified based)
- ✅ OData query parameters and metadata support
- ✅ Content negotiation (Accept header, OData metadata levels)
- ✅ Standard HTTP headers (Location, Content-Location, ETag, Last-Modified)
- ✅ Native HTTP+SSE on `yardb` for agent/IDE tooling, with Python scripts `tools/yardb_mcp*.py` as reference (Cursor config in `.cursor/mcp.json`)

### Technical Excellence
- **Native C++ Build System**: Uses [tester](https://github.com/ruoka/tester) (C++ Builder), a native C++ build system designed for modern C++ projects
- C++23 modules support (`.c++m` extension)
- Cross-platform (Linux, macOS)
- Comprehensive `[yardb]` engine, index, OData, and HTTP integration tests plus CLI smoke harnesses under `tests/`
- Modular architecture with clean separation of concerns
- P1204R0-compliant project structure
- RESTful API following OData principles

## Requirements

### Compiler
- **Clang 21 or higher** (required for C++23 modules and built-in std module support)
- libc++ development libraries with module support

### Linux
- Clang 21+ (`clang++-21`, LLVM at `/usr/lib/llvm-21/`) — CI and devcontainer use apt.llvm.org
- libc++ development libraries (`libc++-21-dev`, `libc++abi-21-dev`)

### macOS
- LLVM 21+ installed at `/usr/local/llvm/` (not Homebrew)
- The build system expects `/usr/local/llvm/bin/clang++` to be available
- System clang from Xcode doesn't fully support C++23 modules

## Building

YarDB uses [tester](https://github.com/ruoka/tester) (C++ Builder), a native C++ build system designed for modern C++ projects with full C++23 module support:

```bash
# Build all programs in debug mode
./tools/CB.sh debug build

# Build in release mode (optimized)
./tools/CB.sh release build

# Build and run tests
./tools/CB.sh debug test --tags='\[yardb\]'

# Clean build artifacts
./tools/CB.sh debug clean

# List all translation units
./tools/CB.sh debug list
```

A name filter is the same slot as `--tags`, and may follow the options (`./tools/CB.sh debug test --jsonl=failures "ETag"`). CB exits 2 if a command gives both. `--timeout=<seconds>` is off by default; `summary.rerun_ids` with `--test-id=<id>` reruns only what failed.

**Build Output**: Artifacts are generated in `build-<os>-<config>/`:
- `build-<os>-<config>/bin/` - Executable programs
- `build-<os>-<config>/obj/` - Object files
- `build-<os>-<config>/pcm/` - Precompiled module files

Example: `build-darwin-debug/`, `build-linux-release/`

## Project Structure

Following [P1204R0](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2018/p1204r0.html):

```
YarDB/
├── YarDB/            # Source directory (P1204R0 Section 4)
│   ├── yar.c++m      # Main yar module
│   ├── yar-engine.*  # Database engine module
│   ├── yar-httpd.*   # HTTP server module
│   ├── yar-index.*   # Indexing module
│   └── yar-metadata.* # Metadata module
├── tests/            # Functional/integration tests (P1204R0 Section 7)
├── deps/             # Dependencies (submodules)
│   ├── net/          # Network library
│   ├── xson/         # JSON/XML library
│   ├── cryptic/       # Cryptographic functions
│   └── tester/       # Testing framework
│
│   Note: std module is built from libc++ source (Clang 21+), not from a submodule
├── build-{os}-{config}/  # Build artifacts (generated, e.g., build-darwin-debug/, build-linux-release/)
├── tools/            # Build tools (CB.sh) and MCP bridge (yardb_mcp.py)
├── .cursor/          # Cursor MCP server config (mcp.json)
└── docs/             # Documentation
```

**Note**: Unit tests are co-located with source files using `.test.c++` extension, as per P1204R0 Section 7.1.

## Programs

### yardb - Database Server

The database server and REST API. See [yardb program documentation](docs/programs.md#yardb---database-server) for options, authentication, endpoints, and status codes.

### yarsh - Interactive Shell

An interactive and pipeable HTTP client. See [yarsh program documentation](docs/programs.md#yarsh---interactive-shell).

### yarproxy - HTTP Fan-out Proxy

A development HTTP fan-out proxy for independent `yardb` instances. Parallel / fault-tolerant multi-instance operation (mainly per microservice) is the aim; `yarproxy` is not that production path yet. See [yarproxy program documentation](docs/programs.md#yarproxy---http-fan-out-proxy).

### yarexport / yarimport - Export, Import, Compaction

Export FSON records as JSONL (`yarexport`, including `--live` for current docs only) and rebuild a database offline (`yarimport`). See [yarexport](docs/programs.md#yarexport---data-export-utility) and [yarimport](docs/programs.md#yarimport---offline-import--compaction).

### MCP server - Agent / IDE bridge

Native MCP HTTP+SSE is built into `yardb` (default on; `--no-mcp` to disable). Python
`tools/yardb_mcp*.py` remain as a reference/oracle. See [programs.md](docs/programs.md#mcp---cursor--agent-client).

| Transport | Entry | Notes |
|-----------|-------|-------|
| **Native HTTP/SSE** | `yardb` (`--mcp`) | `http://127.0.0.1:2112/_sse` (JSON-RPC `POST /_messages/`) |
| **Python stdio** | `tools/yardb_mcp.py` | Reference |
| **Python HTTP/SSE** | `tools/yardb_mcp_sse.py` | Reference (`:8000/sse`) |

```bash
./build-darwin-debug/bin/yardb 2112
# Cursor / client: http://127.0.0.1:2112/_sse

# Optional Python reference bridges
YARDB_URL=http://127.0.0.1:2112 python3 tools/yardb_mcp.py
./tests/mcp/smoke.sh
```

Cursor loads [`.cursor/mcp.json`](.cursor/mcp.json) (`yardb` → native SSE, optional Python reference servers, `tester-cb`).

## Operations

The intended one-service / one-file model, database locking, recovery, backups, request limits, and production constraints are documented in the [Deployment Guide](docs/deployment.md).

## Dependencies

The project uses git submodules for dependencies:
- `net`: Network library / net4cpp ([`v3.6.0`](https://github.com/ruoka/net4cpp/releases/tag/v3.6.0)+)
- `xson`: JSON/FSON library / json4cpp ([`v3.3.0`](https://github.com/ruoka/json4cpp/releases/tag/v3.3.0)+)
- `cryptic`: Cryptographic functions ([`v3.0.2`](https://github.com/ruoka/cryptic/releases/tag/v3.0.2)+)
- `tester`: Testing framework ([`v3.1.1`](https://github.com/ruoka/tester/releases/tag/v3.1.1))

**Versioning:** YarDB [`v2.1.5`](https://github.com/ruoka/YarDB/releases/tag/v2.1.5); SemVer per repo; product majors ≠ dependency majors. Nested `deps/tester` copies move when cryptic, net, and xson do — see [`docs/versioning.md`](docs/versioning.md).

**Note**: The `std` module is built from libc++ source (provided by Clang 21+), not from a submodule. `tools/CB.sh` sources shared bootstrap logic from `deps/tester/tools/CB.sh.core`.

## API Endpoints

See the canonical [Programs Documentation](docs/programs.md#api-endpoints) for endpoints, OData behavior, status codes, headers, and examples.

## License

See [LICENSE](LICENSE) for details.

## Documentation

Start at [docs/README.md](docs/README.md) for the full documentation index. Key guides:

- [OData support](docs/odata.md) - Shipped query options and what is still planned
- [Programs Documentation](docs/programs.md) - `yardb`, `yarsh`, MCP bridge, `yarproxy`, `yarexport`, `yarimport`
- [Development Guide](docs/development.md) - Build, test, roadmap
- [Versioning](docs/versioning.md) - Ecosystem SemVer and shared tester pin rule
- [Deployment Guide](docs/deployment.md) - Production deployment
- [Changelog](docs/changelog.md) - Shipped features and smoke coverage
- [Archived REST API evaluation](docs/archive/rest_api_evaluation.md) - Historical design review
- [Contributing](CONTRIBUTING.md) - Setup, style, and PR workflow
- [Agent / CI guide](AGENTS.md) - JSONL build and test triage
