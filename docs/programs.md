# YarDB Programs

This document describes the various programs included in the YarDB project.

## yardb - Database Server

The main database server that provides a RESTful HTTP API for document storage and retrieval. It is mainly targeted at per-microservice persistence (one owner’s collections, with parallel and fault-tolerant instances as the aim). Other uses are fine when they match that shape; a shared store for many unrelated domains is a weaker fit.

### Purpose

`yardb` is the core database server that:
- Accepts HTTP/1.1 requests
- Stores documents in FSON-encoded format for one service’s dataset
- Provides RESTful CRUD operations
- Manages collections and indexing for that service’s dataset
- Handles concurrent requests in-process (shared locks for reads; exclusive write lock; exclusive `.pid` ownership of each open file today)

### Usage

```bash
yardb [--help] [--clog] [--slog_level=<level>] [--file=<name>] [--bind=<host>] [--pat=<token>] [--pat-file=<path>] [--admin-pat=<token>] [--admin-pat-file=<path>] [service_or_port]
```

### Options

- `--bind=<host>` - Listen address (default: `127.0.0.1`)
  - Use `127.0.0.1` for local development and reverse-proxy deployments
  - Use `--bind=0.0.0.0` for Docker, devcontainers, and Kubernetes port publishing
  - Binding to `0.0.0.0` or `::` **requires** `--pat` or `--pat-file`

- `--file=<name>` - Database file path (default: `yar.db`)
  - The database file stores all collections and documents for this instance
  - If the file doesn't exist, it will be created
  - Prefer one data store per owner (e.g. per microservice); sharing one file across unrelated domains is a weaker fit
  - Opening creates an exclusive `{file}.pid` lock (one writer per open file today); verify no live owner before manually removing a stale lock
  - Parallel / fault-tolerant multi-instance operation for the same owner’s dataset is the product aim; see [deployment.md](deployment.md#availability--scaling)
  - Startup recovers incomplete tails automatically and refuses structurally corrupt files

- `--clog` - Redirect logging to console (stdout/stderr) instead of syslog
  - Useful for development and debugging
  - Default: logs to syslog

- `--slog_level=<level>` - Set syslog severity level (numeric mask)
  - Controls which log levels are output
  - Default: debug level

- `service_or_port` - Port number or service name
  - Default: `2112`
  - Can be a numeric port (e.g., `8080`) or service name (e.g., `http`)

- `--help` - Display usage information

- `--pat=<token>` - Accept a data-API personal access token (repeatable). Clients send `Authorization: Bearer <token>`.
- `--pat-file=<path>` - Load data-API PATs from a file (one token per line; `#` comments allowed). Lines may be plaintext tokens or `sha256:<hex>` pre-hashed values.
- `--admin-pat=<token>` - Accept an admin-API token for `/_*` maintenance routes (`/_reindex`, `/_db/...`; repeatable).
- `--admin-pat-file=<path>` - Load admin-API PATs from a file (same format as `--pat-file`).

When data PATs are configured, ordinary API routes require a valid Bearer token except **`GET /health`**, **`GET /ready`**, and **`GET /metrics`**. When admin PATs are configured, `/_*` routes require an admin token (data PATs are rejected there); without admin PATs, `/_*` falls back to the data PAT. Tokens are stored in memory as SHA-256 hashes of the full `Authorization` header value (e.g. `Bearer <token>`), not plaintext.

### Security Note

**Default bind:** `127.0.0.1` (loopback only). Suitable for local development and when a reverse proxy connects on localhost.

**Docker / devcontainer:** Port forwarding requires `--bind=0.0.0.0` plus PAT authentication.

**Default API:** No PAT flags → open API on the bind address (development only).

**With `--pat` / `--pat-file`:** Bearer PAT required on data routes. Required for `--bind=0.0.0.0`; recommended for any routable deployment. Use TLS at a reverse proxy in production.

**With `--admin-pat` / `--admin-pat-file`:** Separate tokens for maintenance (`/_reindex`, `/_db/...`). Recommended whenever data PATs are shared with clients that must not reindex or change indexes.

**Future:** JWT/OAuth2, RBAC, finer-grained scopes.

**`yarsh`:** send `@Authorization: Bearer <token>` before the request line.

### Example

```bash
# Local development (loopback only)
yardb

# Docker / devcontainer with host port forwarding
yardb --bind=0.0.0.0 --pat=devtoken 2112

# Start server on port 8080 with custom database file
yardb --file=production.db 8080

# Start server with console logging for debugging
yardb --clog --file=test.db 2112
```

### API Endpoints

Once running, `yardb` provides the following REST endpoints:

- `GET /health` - Liveness probe (`{}`); public even when PAT auth is enabled
- `GET /ready` - Readiness probe (`{}` when ready; `503` + `{"status":"starting|draining|stopped|failed"}` otherwise); public even when PAT auth is enabled
- `GET /` - List all collections
- `POST /{collection}` - Create a new document
- `GET /{collection}` - Read all documents in collection
- `GET /{collection}/{id}` - Read document by ID
- `GET /{collection}/{id}/history` - Versions of that live document, newest first. Each row is `timestamp` (when that version was written), `status` (the record's metadata action: `created` on the live version, `updated` on a superseded one) and `document` (the stored body). A missing id is `404`, the same as `GET /{collection}/{id}`
- `PUT /{collection}/{id}` - Replace document by ID (upsert: creates if not exists, updates if exists)
- `PATCH /{collection}/{id}` - Partially update an existing document (`404` if missing; does not create)
- `DELETE /{collection}/{id}` - Delete document by ID. Appends a delete record at the end of the file (collection, `_id`, status `deleted`) and does not rewrite the earlier document. A later `GET` of that id is `404`
- `HEAD /{collection}` - Get collection headers (same as GET but no body)
- `HEAD /{collection}/{id}` - Get document headers (same as GET but no body)
- `GET /$metadata` - OData 4.01 JSON CSDL service metadata
- `POST /$batch` - OData JSON batch: atomicity groups, independent writes, and GET reads outside a group
- `GET /_reindex` - Rebuild all collection indexes
- `GET /_db/{collection}` - Read the stored secondary index (`404` when the collection has none). Does not rebuild it
- `PUT /_db/{collection}` - Configure secondary index keys for a collection (`unique` marks keys that reject duplicate values)
- `PATCH /_db/{collection}` - Add secondary index keys, and unique constraints, incrementally

### HTTP Methods and Status Codes

- **POST**: Creates new document → `201 Created` (with `Location` header)
- **GET**: Retrieves document(s) → `200 OK` (or `404 Not Found` if not found)
- **PUT**: Creates or replaces document → `201 Created` (new) or `200 OK` (updated, with `Content-Location` header)
- **PATCH**: Updates an existing document → `200 OK` (with `Content-Location` header) or `404 Not Found`
- **DELETE**: Deletes document → `204 No Content`
- **HEAD**: Returns headers only → `200 OK` (no body)

`PUT /{collection}/{id}` is an upsert. `PATCH /{collection}/{id}` is update-only and never creates a missing resource.

Additional failures include `413 Payload Too Large` for request bodies over 1 MiB and structured `500 Internal Server Error` responses when a database write fails after rollback.

### Response Headers

- **Location**: Included on `POST` and `PUT` (when creating new resources) - `Location: /collection/{id}`
- **Content-Location**: Included on `PUT` (updates) and `PATCH` - `Content-Location: /collection/{id}`
- **ETag**: Included in all GET, HEAD, PUT, PATCH responses - `ETag: "hex-encoded-position"`
- **Last-Modified**: Included in all GET, HEAD, PUT, PATCH responses - `Last-Modified: <RFC 7231 date>`
- **Content-Type**: Always `application/json` for JSON responses

### Conditional Requests

YarDB supports conditional HTTP requests for efficient caching and optimistic locking:

#### ETag-Based Conditionals

- **If-Match**: Used with PUT/PATCH/DELETE
  - Example: `PUT /users/123` with `If-Match: "abc123"`
  - Returns `412 Precondition Failed` if ETag doesn't match (document was modified)
  - Supports wildcard: `If-Match: *` (matches any existing resource)

- **If-None-Match**: Used with GET/HEAD/POST/PUT
  - Example: `GET /users/123` with `If-None-Match: "abc123"`
  - Returns `304 Not Modified` if ETag matches (resource unchanged)
  - Supports wildcard: `If-None-Match: *` (fails if resource exists)

#### Date-Based Conditionals

- **If-Modified-Since**: Used with GET/HEAD
  - Example: `GET /users/123` with `If-Modified-Since: Wed, 21 Oct 2015 07:28:00 GMT`
  - Returns `304 Not Modified` if document hasn't been modified since the date

- **If-Unmodified-Since**: Used with PUT/PATCH/DELETE
  - Example: `PUT /users/123` with `If-Unmodified-Since: Wed, 21 Oct 2015 07:28:00 GMT`
  - Returns `412 Precondition Failed` if document was modified after the date

### Atomic batch (`POST /$batch`)

`POST /$batch` accepts an OData 4.01 JSON batch body. The method of each request is `delete`, `get`, `patch`, `post`, or `put`, compared case-insensitively. Requests that share an `atomicityGroup` commit together. A request with no group commits on its own, so one failure does not roll back its neighbors. `dependsOn` is an array of earlier request ids; each must already appear in `requests`, and the dependent request runs only after those requests succeed (`424` otherwise, and nothing in its atomicity group is written). A nested `/$batch`, a fragment, or a `/_*` URL is rejected with `422` before anything is applied. The 1 MiB body limit applies to the whole batch (`413`). Authentication is the data PAT used for a single document write; when an admin PAT is configured it is not accepted here.

```json
{"requests":[{"id":"1","method":"POST","url":"orders","headers":{"If-Match":"\"12\""},"body":{"name":"Ada"},"atomicityGroup":"g1"}]}
```

`GET` is an individual request and stays outside any `atomicityGroup`. A `GET` that carries `atomicityGroup`, or any body other than JSON `null`, is `422` and the batch applies nothing. The URL is a document (`/transactions/42`) or a collection read with the same query options as a standalone `GET` (`$filter`, `$search`, `$select`, `$top`, `$skip`, `$orderby`, `$count`, `$expand`, `$compute`, `$apply`). The read uses that standalone path, so the individual status, headers, and body match it. The outer HTTP status stays `200`. `dependsOn` applies to a `GET` as well: when a dependency failed, the `GET` is not executed and its response is `424`. A `GET` does not take the group's write lock and does not append a log record. A later write group in the same batch still sees the store as those reads left it.

Several known rows are several short reads, not one `UID in (...)` list. The 8192-character `$filter` guard is unchanged. One batch can read two documents by equality:

```json
{"requests":[{"id":"tx1","method":"get","url":"/transactions?$filter=UID eq 'TX-1'"},{"id":"tx2","method":"get","url":"/transactions?$filter=UID eq 'TX-2'"}]}
```

Requests in one group must be adjacent in `requests`. Each group is committed on its own, in order. A later group that fails does not roll back an earlier group in the same POST. Inside a group the allowed methods are `POST`, `PUT`, `PATCH`, and `DELETE` on collection documents (`/collection` or `/collection/id`).

The engine holds `m_rwlock` for the whole group, so a reader never observes a half-applied group. It appends a `group_begin` record, then one `created` record per new document version, then one delete record per `DELETE` (collection, `_id`, status `deleted`), then a `group_commit` record. The commit body lists prior file positions to mark `updated`. Those updated status bytes are written only after the commit record is flushed. A delete does not rewrite the earlier document. Priors stay live on disk until that commit is durable, so a crash cannot drop the previous row. A crash that loses the commit record truncates the whole group, including its delete records.

Reopen keeps the existing torn-tail trim, then discards a group that has no commit record by truncating at `group_begin`. If a commit record is durable but its updated status bytes did not finish, reopen applies the listed positions before indexing. A delete record in a committed group hides that `_id` even when the earlier document is still status `created`. Older files may still list delete positions in a commit record; reopen applies those in-place tombstones before indexing. Two `created` rows for one `_id` are still healed by the dual-live rule (the later row wins, the earlier status becomes `updated`).

Each successful create, replace, or update returns that document's ETag (the new record's file position), the same value a single write would return. `DELETE` is `204` with no ETag. `If-Match` / `If-None-Match` / `If-Unmodified-Since` are evaluated against the version visible at that step in the group, before any byte is appended. One failure fails the group and nothing in it is applied. `dependsOn` orders requests and skips a request whose dependency failed; it does not copy that request's new ETag into a later `If-Match`. `If-Match` of a specific ETag still does not observe a successor written earlier in the same group. `If-Match: *` still means the document must already exist.

The HTTP status of a well-formed batch is `200`. The body is `{"responses":[{"id","status","headers","body"}]}`. A failed group contributes the failing request's id, status (`404`, `409`, `412`, …), and error body. An I/O failure is `500` on that request; earlier groups in the POST stay committed.

### Secondary indexes

A secondary index is part of the database file. `PUT` or `PATCH /_db/{collection}` stores it as a document in the `_db` collection: the field names in `keys`, and any of those names that must be unique in `unique`. When `yardb` opens the file it builds the in-memory indexes from the stored documents and those `_db` rows. That happens once, in the database process.

A client connects with HTTP. Opening a connection does not create, drop, or rebuild an index. `GET /_db/{collection}` returns the stored configuration (`404` when that collection has none) and does not walk the file.

The first declaration of a collection is a `PUT` or `PATCH`. Adding a key or a unique name that is not stored yet is another `PATCH`. Those requests scan the live documents, because the new key has to be filled and a new unique constraint has to be checked. `GET /_reindex` is the explicit rebuild of every index.

A key whose name joins field names with `+`, such as `service+type+status`, is the compound of those fields. It is not a field on the document. Insert and erase build the posting list from the named fields, including documents already stored. A count of equality on exactly those fields is the size of that list.

A posting list holds the `_id` and the file position of each live document under that key, in `_id` order. A new document has the largest `_id`, so its posting is appended. An update keeps the document's place and moves its position. Opening the file and declaring a key fill the lists in `_id` order. A query does not sort a list.

A filter that names several indexed fields intersects their posting lists by `_id`. An exact bound is `eq`, or one `gt`/`ge` with one `lt`/`le`. A range is the union of the lists of its keys. The shortest bound drives. A range of more than 64 keys joins only as that driver; otherwise `document.match` checks it on the rows the intersection leaves. A bound on `_id` (`gt`, `ge`, `lt`, `le`) trims each list to that range first, so an `_id` cursor page beside an indexed `eq` reads only rows after the cursor, in `_id` order. `$desc` walks the intersection backward. A range alone, with no `_id` bound and no `$top` or `$skip`, walks its keys in key order. `$ne` and `in` stay a candidate scan.

Sending the same `keys` and `unique` again returns the configuration already stored and leaves the file alone. A client that wants `UID` unique reads `GET /_db/{collection}` and sends `PATCH` only when `UID` is missing from `keys` or from `unique`. Repeating that declaration on every connect used to call `reindex()` and reread the whole file once per collection. That is what made a service slow to listen.

### Unique secondary indexes

`PUT /_db/{collection}` and `PATCH /_db/{collection}` take `keys`. `unique` is an optional array of those key names, for example `{"keys":["UID"],"unique":["UID"]}`. A name in `unique` that is not an index key (this request or an existing key) is `400`. Malformed `unique` — not an array of field names, or `_id` — is `400`. The constraint is stored on the `_db` document and restored on reopen, `reindex`, and `yarimport`. `PATCH` adds unique names the same way it adds keys. It does not remove them.

A unique field may be missing or JSON `null`; those values do not collide. A present object or array is rejected. Two live documents cannot share the same primitive value (`1` and `"1"` stay distinct, as they do for ordinary secondary keys). `POST`, `PUT`, `PATCH`, and `$batch` check the constraint before appending. A duplicate answers `409 Conflict` with `Location: /{collection}/{id}` of a document that already holds the value, so the client can read it and decide replay versus conflict. The same document may keep or change its own value when the new value is free. `DELETE` releases the value.

Declaring `unique` when live documents already share a value, or when a live value is an object or array, is `409` and leaves the previous index unchanged. Inside a `$batch` group the check sees earlier requests in that group. The failing response carries the same `409` and `Location`. If that owner existed only inside the failed group, the group writes nothing and a later `GET` of `Location` is `404`. If the owner was already stored, it remains.

### OData Query Parameters

YarDB implements OData-compliant query parameters for advanced querying:

- **`$top=n`** - Limit number of results (pagination)
  - Example: `GET /users?$top=10`

- **`$skip=n`** - Skip number of results (pagination). A deep page still walks every row it skips. A request that uses only `$skip` is unchanged
  - Example: `GET /users?$skip=20`

- **`$skiptoken`** - Resume a later `$top` page after the last row already returned. The body stays a JSON array. When another row exists, the response has `Link: </collection?$skiptoken=...>; rel="next"`. The client follows that URL as-is. The link keeps `$filter`, `$search`, `$orderby`, `$top`, and `$select`, and drops `$skip`. The token is opaque base64url and is a keyset, not a count of rows. With no `$orderby` the key is the last row's `_id` and the next read starts at the next primary key (`$desc=true` walks that order backward). With `$orderby` the key is the last row's sort values plus `_id`, and the next page is the rows strictly after that tuple. `$skip` together with `$skiptoken` is 422. A malformed token, or a token from a different sort, is 422. Omitting `$top` returns every match and no next link
  - Example: `GET /users?$top=10`, then `GET` the `Link` header URL

- **`$deltaToken`** - Changes for this collection since a cursor into the append-only file. The body is a JSON object, not an array: `{"value":[...],"deltaToken":"<next>"}`. `value` lists each new or updated document in file order, and each delete as `{"_id":1,"@removed":{"reason":"deleted"}}`. The delete entry comes from a delete record appended by `DELETE` (or a `$batch` delete), not from an in-place status byte. `deltaToken` is the file offset to send on the next call; pass it back as `$deltaToken=<token>`. A missing value (`?$deltaToken`) or an empty one (`?$deltaToken=`) reads from the start and still returns a token. A token that is not the start of a record, or is past the end of the file, is `400` with message `Unknown $deltaToken`. Combining `$deltaToken` with any other query option is `422`. The cursor is an offset in the shared data file, so a write to another collection advances it without adding a row here
  - Example: `GET /orders?$deltaToken=`, then `GET /orders?$deltaToken=18432`

- **`$orderby=field [asc|desc], ...`** - Sort by up to 8 top-level fields. Each field has its own direction; a missing direction is ascending. Applied after `$filter` and `$search`, before `$skip`/`$top`. A missing or null value sorts after a present one, then `_id` ascending breaks a remaining tie.
  - Examples: `GET /users?$orderby=country,age desc`, `GET /trades?$orderby=settlementDate,tradeDate,creationDateTime,UID`

- **`$filter=expression`** - Filter documents
  - Comparison operators: `eq`, `ne`, `gt`, `ge`, `lt`, `le`
  - Logical operators: `not`, `and`, `or` (OData precedence: `not` > `and` > `or`)
  - `in` operator: `status in ('active','pending')` or `id in (1, 2, 3)`
  - Nested paths: `Customer/Country eq 'USA'`, `startswith(Customer/Name, 'Ac')` (nested objects only). A repeated group needs `any` or `all`: `Items/any(d:d/Quantity gt 100)`, `lines/all(l: l/qty gt 0)`, `options/any(o: o/securitiesMovements/any(m: m/instrument eq 'FI0009000681'))`. A path through an array without `any` or `all` matches nothing. `any()` is true only when the array is not empty. `all` is true when every element matches, and an empty array matches. A missing path or a non-array matches neither. `all()` is rejected. More than 8 nested lambdas is rejected.
  - String functions:
    - `startswith(field, 'prefix')` — index-backed when `field` is a top-level secondary index key; otherwise post-filter. `startswith(tolower(field), 'ab')` is a post-filter
    - `contains(field, 'substring')`, `endswith(field, 'suffix')` — post-filter only, and the comparison stays case-sensitive. Case-insensitive matching is `contains(tolower(field), tolower('text'))`. `toupper` is the inverse. Both fold ASCII `A-Z` and `a-z` only, and either argument may be wrapped. `tolower` / `toupper` may also wrap either side of `eq`, `ne`, `gt`, `ge`, `lt`, and `le`
    - `indexof(field,'text')` — zero-based index of the first match, or `-1`. `substring(field,start)` and `substring(field,start,length)` — zero-based; past the end is empty. `length(field)` — the string's length. `year(field)`, `month(field)`, `day(field)` — calendar part of a `YYYY-MM-DD` date, an ISO-8601 timestamp (the date as written), or a timestamp value (UTC). Each is a post-filter used in a comparison: `indexof(name,'Bond') ge 0`, `substring(isin,0,2) eq 'FI'`, `length(name) gt 3`, `year(tradeDate) eq 2026`. A missing field or the wrong type compares false. Bad arity or syntax is 422
  - Example: `GET /users?$filter=status ne 'deleted'`, `GET /users?$filter=not%20contains(email,'@example')`, `GET /users?$filter=startswith(name,'A')` (requires `name` indexed), `GET /trades?$filter=year(tradeDate)%20eq%202026`
  - Indexed primitive types remain distinct (`1`, `1.0`, `"1"`, and `true` are separate keys); numeric ranges use numeric ordering

- **`$search=phrase`** - Keep documents whose string values contain the phrase
  - The phrase is one literal substring, matched the same way `contains` matches: case-sensitive, no wildcards. `GET /instruments?$search=Bond` keeps a document when `Bond` occurs in any string value
  - Nested objects and arrays are scanned. Object keys are not. Numbers, booleans, nulls, and timestamps are not turned into text, and `@odata.*` annotations are not searched
  - AND with `$filter`. Empty `$search` is 422
  - Runs at the same point as `$filter`: after `$compute` and `$apply`, before `$orderby` / `$skip` / `$top` / `$expand` / `$select`. `$count=true` counts the same rows. The `$skiptoken` link keeps `$search`
  - Example: `GET /instruments?$search=Bond`, `GET /instruments?$search=Bond&$filter=currency%20eq%20'EUR'`

- **`$select=field1,field2`** - Project specific fields
  - Example: `GET /users?$select=name,email`
  - Note: `_id` field is always included

- **`$count=true`** - Return count of matching documents instead of items
  - Returns a JSON number in the response body (e.g. `42`)
  - Works with `$filter` (including `or`, `ne`, and string functions) and `$search`
  - Counts the posting intersection without reading a document when every term of the filter is `_id` or an indexed top-level field bounded by `$eq`/`$gt`/`$gte`/`$lt`/`$lte` and every term joined the intersection, and when it is equality on exactly the fields of a compound key. Otherwise it reads the rows the intersection leaves and applies `document.match`
  - When the filter also names `_id` with `$gt`/`$gte`/`$lt`/`$lte` beside an indexed field, each posting list is trimmed to that `_id` range before the intersection, so the read visits no row outside it. `$orderby=_id` alone, ascending or descending, streams with `$top` like an unordered primary walk, and its `$skiptoken` resumes after the last `_id`
  - Example: `GET /users?$count=true`, `GET /users?$count=true&$filter=age%20gt%2025`

- **`$expand=relatedEntity`** - Nest related documents using the relationship convention: navigation name is singular snake_case; related collection is the plural. Prefer field `{singular}_id` → related `_id`. Otherwise, for each unique secondary key `U` on the related collection (`PUT`/`PATCH /_db/...` `unique`), field `{singular}_{U}` (e.g. `customer_UID` → `customers.UID`, `instrument_isin` → `instruments.isin`) looks up that unique key. Non-unique secondaries are not used. Missing FK fields leave the document unchanged; a present but unusable FK, or a missing target, nests `null`. Applied before `$select`. Multiple navigations: comma-separated. A navigation may take `$select`: `GET /orders?$expand=customer($select=name)`, `GET /holdings?$expand=instrument($select=symbol)`, or `GET /holdings?$expand=instrument($select=name,isin)`. The nested object keeps those properties, and `_id` when `_id` is not listed. A named property that is absent is omitted. Options inside the parentheses are separated by `;`. Any option other than `$select` is 422, including `$expand=instrument($isin=isin)` (that is not a join key). An empty `$select`, a nested path, or a field name that is not a top-level identifier is 422.

- **`$compute`** — project arithmetic aliases before `$filter` / `$search` / `$select` / paging (OData evaluation order):
  - Example: `GET /lines?$compute=Price mul Qty as LineTotal&$filter=LineTotal gt 10&$select=LineTotal`
  - Operators: `add`, `sub`, `mul`, `div` (top-level numeric fields)
  - Works with `$count=true` (count after compute + optional `$filter` / `$search` on the rows)
  - Not combined with `$apply` (422); use `compute(...)` inside `$apply` instead

- **`$apply`** — slash-separated transform pipeline:
  - Examples:
    - `GET /orders?$apply=groupby((status),aggregate(amount with sum as Total))`
    - `GET /orders?$apply=groupby((country,status),aggregate(amount with sum as Total))`
    - `GET /orders?$apply=groupby((country,status))`
    - `GET /orders?$apply=filter(status eq 'active')/groupby((country),aggregate(amount with sum as Total))`
    - `GET /lines?$apply=compute(Price mul Qty as LineTotal)/aggregate(LineTotal with sum as Revenue)`
    - `GET /orders?$apply=aggregate($count as Total)`
    - `GET /orders?$apply=groupby((country,status),aggregate($count as Count))`
  - Steps: `filter(...)`, `compute(...)`, `groupby((field,...))`, `groupby((field,...),aggregate(...))`, `aggregate(...)`
  - Several names in the group list form one tuple. A missing grouping property is JSON `null` in that column. An empty set is `[]`
  - Aggregate methods: `sum`, `average`, `min`, `max`, and `$count` (`aggregate($count as Alias)` counts every instance; an empty set is `0`)
  - Optional sibling `$filter` runs after `$apply` (aggregate aliases are visible); pre-aggregation narrowing uses pipeline `filter(...)`. Sibling `$search` runs at that same point and is AND-ed with `$filter`
  - Not combined with `$top` / `$skip` / `$orderby` / `$select` / `$expand` / `$count` / `$compute` (422)
  - Full supported-vs-pipeline list: [odata.md](odata.md)

### OData Metadata

YarDB supports OData metadata in two ways:

#### 1. Metadata Endpoint

The `GET /$metadata` endpoint returns OData 4.01 JSON CSDL (Common Schema Definition Language) metadata describing all collections and their schemas:

```
GET /$metadata
```

Response (OData 4.01 JSON CSDL format):
```json
{
  "$Version": "4.01",
  "$EntityContainer": "DefaultContainer",
  "EntitySets": [
    {
      "Name": "users",
      "EntityType": "Default.users"
    },
    {
      "Name": "orders",
      "EntityType": "Default.orders"
    }
  ],
  "EntityTypes": [
    {
      "Name": "users",
      "Key": [
        {
          "PropertyRef": [
            {
              "Name": "_id"
            }
          ]
        }
      ],
      "Property": [
        {
          "Name": "_id",
          "Type": "Edm.Int64",
          "Nullable": false
        },
        {
          "Name": "name",
          "Type": "Edm.String",
          "Nullable": true
        },
        {
          "Name": "age",
          "Type": "Edm.Int64",
          "Nullable": true
        },
        {
          "Name": "salary",
          "Type": "Edm.Double",
          "Nullable": true
        },
        {
          "Name": "active",
          "Type": "Edm.Boolean",
          "Nullable": true
        }
      ]
    }
  ]
}
```

The metadata endpoint automatically infers schemas from existing documents in collections. Field types are mapped as follows:
- **Strings** → `Edm.String`
- **Integers** → `Edm.Int64`
- **Floating-point numbers** → `Edm.Double`
- **Booleans** → `Edm.Boolean`
- **Objects and arrays** → `Edm.String` (serialized as JSON strings)

The `_id` field is always included as a non-nullable `Edm.Int64` key field for all entity types.

#### 2. Metadata in Responses

YarDB supports OData metadata formats via the `Accept` header:

- **`application/json;odata=fullmetadata`** - Includes `@odata.context`, `@odata.id`, `@odata.editLink`, and `@odata.etag` on a GET
- **`application/json;odata=minimalmetadata`** - Includes `@odata.context`, and `@odata.etag` on a GET
- **`application/json;odata=nometadata`** or default - Plain JSON (no metadata)

Under minimal or full metadata, a GET names each entity's version in `@odata.etag`, the same value as that document's `ETag` header. A collection read stamps each row under the same lock as its body, so `If-Match` with that value writes over the version that was read, and a later write is `412`. `$select`, an `or` filter and a `$batch` GET keep it; a `$batch` GET takes `Accept` from its `headers`. Plain JSON carries no annotation. A write body is stored as sent, annotations included, so a client that writes a read row back whole drops its `@odata.*` keys first.

Example request:
```
GET /users/1
Accept: application/json;odata=fullmetadata
```

Response:
```json
{
  "@odata.context": "/$metadata#users/$entity",
  "@odata.id": "/users/1",
  "@odata.editLink": "/users/1",
  "_id": 1,
  "name": "John",
  "email": "john@example.com"
}
```

### Content Negotiation

- YarDB accepts `Accept` header for content type negotiation
- Supported content types: `application/json`, `application/json;odata=fullmetadata`, `application/json;odata=minimalmetadata`
- Returns `406 Not Acceptable` for unsupported content types

## yarsh - Interactive Shell

An interactive command-line client for connecting to and interacting with a yardb server.

### Purpose

`yarsh` provides an interactive shell interface for:
- Testing database operations
- Manual data entry and retrieval
- Debugging and development
- Administrative tasks

### Usage

```bash
yarsh [--help] [URL]
```

### Options

- `URL` - Server URL to connect to (default: `http://localhost:2112`)
- `--help` - Display usage information

### Commands

Once connected, enter an HTTP method and path on one line. For `POST`/`PUT`/`PATCH`, provide JSON on the following line(s). Type `HELP` or `EXIT` at the method prompt.

#### Data Operations

- `POST /collection` - Create a new document (JSON body follows). Optional integer `_id` is allowed when unused; duplicate `_id` returns `409 Conflict`
- `PUT /collection/id` - Replace document by ID (JSON body follows)
- `PATCH /collection/id` - Update an existing document (`404` if missing; JSON body follows)
- `GET /collection/{id}` - Read document by ID
- `GET /collection?...` - Read collection with OData query parameters (`$top`, `$skip`, `$skiptoken`, `$orderby`, `$filter`, `$search`, `$select`, `$count=true`, `$expand`, `$compute`, `$apply`, `$deltaToken`)
- `HEAD /collection/{id}` - Read headers only (no response body)
- `DELETE /collection/id` - Delete document by ID (appends a delete record; does not rewrite the earlier document)

#### Administrative Commands

- `GET /health` - Liveness probe (`{}`); public even when PAT auth is enabled
- `GET /ready` - Readiness probe (`{}` when ready; `503` + `{"status":"starting|draining|stopped|failed"}` otherwise); public even when PAT auth is enabled
- `GET /` - List all collections
- `GET /$metadata` - OData JSON CSDL metadata
- `GET /_reindex` - Reindex all collections
- `GET /_db/collection` - Read the stored secondary index (`404` when the collection has none)
- `PUT /_db/collection` - Configure secondary indexes (JSON body: `{"keys":["field"],"unique":["field"]}`)
- `PATCH /_db/collection` - Add secondary indexes, and unique constraints, incrementally

#### Optional Request Headers

Before the JSON body (or before the next request for `GET`/`HEAD`/`DELETE`), you may send optional headers — one per line, prefixed with `@`:

```
@Accept: application/json;odata=minimalmetadata
@If-Match: "etag-value"
@If-None-Match: "etag-value"
```

`@Accept` overrides the default `application/json`. Other `@` lines are sent as HTTP headers (names are lowercased).

#### Shell Commands

- `HELP` - Display help text with available commands
- `EXIT` - Exit the shell and close connection

### Example Session

```bash
$ yarsh http://localhost:2112

Enter restful request: GET /
Enter restful request: POST /users
{"name":"John","email":"john@example.com"}

Enter restful request: GET /users/1
Enter restful request: GET /users?$count=true&$filter=status%20ne%20'deleted'
Enter restful request: @If-None-Match: "abc123"
GET /users/1
Enter restful request: EXIT
```

### Smoke tests (piped stdin)

Starts a local `yardb`, pipes commands into `yarsh`, and asserts on status lines, headers, and bodies:

```bash
./tests/yarsh/smoke.sh
./tests/yarsh/smoke.sh --case count
./tests/yarsh/smoke.sh --jsonl   # machine-readable output for CI
```

`tools/cli_test.sh` is a thin wrapper around the same harness. Piped scripts use **one JSON line** per `POST`/`PUT`/`PATCH` body so multiple commands can run in one session.

Cases: `crud`, `put`, `patch`, `count`, `top_skip`, `orderby`, `select`, `filter_eq_gt`, `filter_in`, `filter_ne`, `filter_or`, `filter_startswith`, `head`, `if_none_match`, `bad_json`, `auth_required`, `auth_crud`.

## MCP - Cursor / agent client

YarDB exposes [MCP](https://modelcontextprotocol.io/) tools over native HTTP+SSE inside `yardb`
(net4cpp `http::mcp`). Python bridges remain as a reference/oracle.

| Transport | Entry | Notes |
|-----------|-------|-------|
| **Native HTTP/SSE** (default) | `yardb` (`--mcp`, `--no-mcp` to disable) | `GET /_sse` + `POST /_messages/`; engine-backed tools; Host/Origin guards |
| **Native Streamable HTTP** (default) | `yardb` (`--mcp`, `--no-mcp` to disable) | `POST /mcp` with `MCP-Session-Id`; `mcp` is not a data collection |
| **Python stdio** (reference) | `tools/yardb_mcp.py` | stdlib only; proxies HTTP to a running `yardb` |
| **Python HTTP/SSE** (reference) | `tools/yardb_mcp_sse.py` | optional deps; default `http://127.0.0.1:8000/sse` |

### Native usage

```bash
./build-darwin-debug/bin/yardb --clog 2112
# MCP URL for Cursor / clients:
#   http://127.0.0.1:2112/_sse
# JSON-RPC posts go to /_messages/?session_id=… (reserved '_' prefix; /messages stays a data collection)
```

Tools call the database engine in-process (not a second HTTP hop). DNS-rebinding
protection uses Host/Origin allowlists from `http::mcp` (localhost defaults plus the
configured `--bind` host).

### Python reference bridges

The Python SSE bridge still enables Host/Origin allowlists, refuses any-address
wildcards (including getaddrinfo aliases such as `0` / `::0`), and when
`YARDB_MCP_SSE_HOST` is loopback refuses non-loopback peers (so
`uvicorn … --host 0.0.0.0` cannot Host-spoof past the env gate). Prefer
`python tools/yardb_mcp_sse.py` so bind host matches the env.

```bash
# Stdio (clients usually spawn this)
YARDB_URL=http://127.0.0.1:2112 python3 tools/yardb_mcp.py

# SSE bridge (separate process on :8000)
python3 -m venv tools/.venv-mcp-sse
tools/.venv-mcp-sse/bin/pip install -r tools/requirements-mcp-sse.txt
YARDB_URL=http://127.0.0.1:2112 tools/.venv-mcp-sse/bin/python tools/yardb_mcp_sse.py
```

| Environment | Meaning |
|-------------|---------|
| `YARDB_URL` | Base yardb URL for Python bridges (default `http://127.0.0.1:2112`) |
| `YARDB_PAT` | Optional Bearer token when `yardb --pat` is configured |
| `YARDB_MCP_SSE_HOST` | Python SSE bind host (default `127.0.0.1`; any-address wildcards and aliases refused; loopback env rejects non-loopback peers under uvicorn) |
| `YARDB_MCP_SSE_PORT` | Python SSE bind port (default `8000`) |

### Cursor

[`.cursor/mcp.json`](../.cursor/mcp.json) registers:

- `yardb` — native SSE at `http://127.0.0.1:2112/_sse` (start `yardb` first)
- `yardb-python-stdio` / `yardb-python-sse` — reference Python bridges

### Tools

Same tool names as the Python bridges (`health`, `ready`, `list_collections`, `metadata`,
`query_collection`, CRUD, `configure_indexes`, `reindex`). Native tools use the engine
directly; Python tools proxy the REST/OData HTTP API.

### Smoke tests

```bash
./tests/mcp/smoke.sh                 # Python stdio oracle (still useful)
./tests/mcp/smoke.sh --case sse      # optional Python SSE
./tools/CB.sh debug test "native MCP"
```

## yarproxy - HTTP Fan-out Proxy

Forwards HTTP requests to multiple independent `yardb` backends. Each backend has its own database file. The long-term aim (mainly for the microservice case) is parallel, fault-tolerant instances per owner; `yarproxy` today is only a development fan-out, not that production path.

### Purpose

`yarproxy` is a thin HTTP forwarder for development and testing:
- **Read fan-out** (GET, HEAD): round-robin — one backend per request
- **Write fan-out** (POST, PUT, PATCH, DELETE): same request sent to every backend

It does not implement database replication, leader election, or conflict resolution. Those belong to the per-service multi-instance roadmap in [deployment.md](deployment.md#availability--scaling).

### Usage

```bash
yarproxy [--help] [--clog] [--slog_level=<level>] --replica=<URL> [service_or_port]
```

### Options

- `--replica=<URL>` - Add a backend `yardb` URL
  - Repeat for each instance (at least one required)
  - Example: `--replica=http://localhost:2112`

- `--clog` - Redirect logging to console instead of syslog

- `--slog_level=<level>` - Set syslog severity level

- `service_or_port` - Port number for proxy server (default: `2113`)

- `--help` - Display usage information

### Behavior

#### Read Operations (GET, HEAD)
- Round-robin across backends: each request hits **one** backend
- `any_of` retry can reach the next backend if a connection is dead
- Backends may return **different data** (separate DB files)

#### Write Operations (POST, PUT, PATCH, DELETE)
- Request is forwarded to **all** backends
- Client receives **one** response — from the last backend in the list
- Failures on individual backends are not surfaced to the client today
- `_id` values and timestamps may **diverge** across backends

#### Header forwarding
- Forwards end-to-end headers to backends, including **`Authorization`** and **`X-Correlation-ID`**
- Rewrites **`Host`** to each backend's `--replica` host:port
- Strips hop-by-hop headers (`Connection`, `Keep-Alive`, etc.) before forwarding

### Limitations

| Topic | Reality |
|-------|---------|
| Consistency | None — independent databases |
| Partial write failure | Silent — some backends may miss a write |
| Failover | Best-effort on reads only; not HA |
| Production use | Not recommended without external orchestration |

### Example

```bash
# Proxy with two backends, listening on port 2113
yarproxy --replica=http://localhost:2112 --replica=http://localhost:2114 2113

# Three backends, console logging (e.g. tests/yar.sh demo)
yarproxy --clog --replica=http://db1:2112 --replica=http://db2:2112 --replica=http://db3:2112 8080
```

### Use Cases

- **Local testing**: Single client port in front of multiple `yardb` instances (`tests/yar.sh`)
- **Read experiments**: Observe round-robin across independent datasets
- **Write fan-out demos**: Broadcast creates/updates to several empty databases started together

Not suitable yet for: production HA, guaranteed replication, or strongly consistent reads after writes for a microservice’s dataset.

### Smoke tests

```bash
./tests/yarproxy/smoke.sh
./tests/yarproxy/smoke.sh --replicas=5
./tests/yarproxy/smoke.sh --jsonl
./tests/yarproxy/smoke.sh --case write_fanout
```

Cases: `no_replicas`, `help`, `proxy_crud`, `write_fanout`, `read_round_robin`, `header_forward_auth`, `header_forward_correlation`. Default: 2 backends; override with `--replicas=N` or `REPLICA_COUNT=N`.

## yarexport - Data Export Utility

Exports database contents from the FSON-encoded database file to JSONL on stdout.

### Purpose

`yarexport` is a utility for:
- **Data migration**: Export data for backup or migration
- **Debugging**: Inspect database contents in human-readable format
- **Analysis**: Extract data for external analysis tools
- **Recovery**: Export data from corrupted or problematic databases
- **Compaction**: `--live` export of current documents only (pair with `yarimport`)

### Usage

```bash
yarexport [--help] [--file=<name>] [--live]
```

### Options

- `--file=<name>` - Database file to export (default: `yar.db`)
- `--live` - Export only current documents via the database engine (heals dual-live crash windows); omit history, tombstones, and file positions
- `--help` - Display usage information

### Output Format

**Full export** (default) includes:
- `collection`, `status`, `timestamp`, `position`, `previous`, `document`
- A delete is a record at the end of the file with `status` `deleted` and `document` `{"_id": ...}`. The earlier document is still in the file with its original bytes. `--live` omits that history and does not emit the deleted id

**Live export** (`--live`) includes:
- `collection`, `document` (current versions only, including live `_db` index configs)

Output is JSONL: one JSON object per line (no trailing commas). Stop `yardb` before exporting the same database file.

### Example

```bash
# Export default database file (stop yardb first if it uses yar.db)
yarexport > export.jsonl

# Export specific database file
yarexport --file=production.db > production_export.jsonl

# Live-only export for compaction
yarexport --file=production.db --live > live.jsonl

# Export and filter with jq
yarexport --file=mydb.db | jq 'select(.collection=="users")'
```

### Smoke tests

```bash
./tests/yarexport/smoke.sh
./tests/yarexport/smoke.sh --jsonl
./tests/yarexport/smoke.sh --case export_live
./tests/yarexport/smoke.sh --case compact_roundtrip
```

Cases: `export_empty`, `export_seeded`, `export_live`, `compact_roundtrip`, `missing_file`, `help`.

### Use Cases

- **Backup**: Create JSONL backups of database contents
- **Migration**: Export data for migration to another system
- **Debugging**: Inspect database contents when server is not running
- **Data Analysis**: Extract data for analysis with external tools
- **Recovery**: Export data from databases that cannot be started
- **Compaction**: Reclaim space from updates/deletes via live export + `yarimport`

## yarimport - Offline Import / Compaction

Rebuilds a FSON database from live JSONL produced by `yarexport --live`.

### Purpose

- Offline compaction (drop history and tombstones)
- Restore from a live-only backup
- Preserve `_id` values and secondary index configuration (`_db`)

### Usage

```bash
yarimport [--help] [--file=<name>] [--input=<path>] [--force]
```

### Options

- `--file=<name>` - Output database path (default: `yar.db`)
- `--input=<path>` - JSONL input (default: stdin)
- `--force` - Replace an existing non-empty output file after a successful import
- `--help` - Display usage information

### Compaction workflow

```bash
# 1. Stop yardb
# 2. Export current documents only
yarexport --file=production.db --live > /tmp/live.jsonl

# 3. Import into a new file
yarimport --file=production.db.new --input=/tmp/live.jsonl

# 4. Swap and restart
mv production.db production.db.bak
mv production.db.new production.db
# start yardb --file=production.db
```

`yarimport` validates the full JSONL input first, builds a unique per-pid staging sidecar (`*.yarimport.<pid>.tmp`), then installs it over `--file` only after create/index/reindex succeed (`rename` with `--force`, hard-link otherwise so a newly appearing target is not clobbered). A failed `--force` run therefore leaves any existing database intact. It refuses to run when `{file}.pid` exists (stop yardb first; remove a stale lock only after verifying no live owner). It refuses `status=updated` / `status=deleted` rows (use `--live` export). Secondary indexes are restored from live `_db` rows via `engine.index()`, then `reindex()`.

