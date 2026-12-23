# YarDB Changelog

Shipped features, fixes, and test harness work. **Newest first** within each month.

For planned work see [development.md](development.md#development-roadmap). Historical design evaluations live under [archive/](archive/).

**Current release:** [`v2.1.5`](https://github.com/ruoka/YarDB/releases/tag/v2.1.5).

---

## December 2026

### HTTP

| Item | Summary |
|------|---------|
| **RFC 9457 problem details** | Store HTTP errors use `http::problem_details` from net `c860995`. Bodies carry `type`, `title`, `status`, and `detail` with `Content-Type: application/problem+json`. Conflict responses still set `Location`. MCP JSON-RPC tool payloads stay tool results. |
| **Capped HTTP client** | `deps/net` on the v2.1.4 tag is `facc830`. The client caps a response before allocating it and discards an interim `1xx` before the final response. |
| **Library pins after v2.1.4** | Master pins tester [`v3.1.1`](https://github.com/ruoka/tester/releases/tag/v3.1.1) (`f6cd8b6`), net4cpp `c860995` (RFC 9457 `problem_details`, after Streamable HTTP and [`v3.6.0`](https://github.com/ruoka/net4cpp/releases/tag/v3.6.0)), json4cpp [`v3.3.0`](https://github.com/ruoka/json4cpp/releases/tag/v3.3.0) (`92ef62c`), and cryptic [`v3.0.2`](https://github.com/ruoka/cryptic/releases/tag/v3.0.2) (`fa3585b`). The three library commits record that tester pin and keep their own numbers. YarDB’s own number stays v2.1.4. |
| **Streamable HTTP `/mcp`** | `POST /mcp` is MCP Streamable HTTP, not a collection create. `mcp` is a reserved collection name. `--no-mcp` answers `/mcp` with 404. |

### Query

| Item | Summary |
|------|---------|
| **Whole-number `$expand` foreign key** | `$expand` resolves `{singular}_id` when the value is a whole JSON number such as `1.0`. A non-integer such as `1.5` still nests null. |
| **`$compute` left to right** | A comma-separated `$compute` evaluates each clause on the document produced by the clause before it, so a later alias can use an earlier one. A `$filter` on that alias sees the computed value. |
| **`$expand` with `$select`** | `$select` keeps `$expand` navigations. A query that names both returns the projected fields and the related documents. |
| **Double `_id` equality on resume** | A non-integer `_id` equality stays in force when `$skiptoken` points at a smaller id. `_id eq 2.0` still matches on the next page of an `or` filter after the first page returned the other branch. |
| **Or-filter paging** | An `or` filter returns rows in `_id` order. `$skiptoken` resumes by `_id`, so a row in a later branch with a smaller `_id` appears on the following page instead of falling behind the cursor. |
| **Non-integer `_id` resume** | A double, null, or string comparison on `_id` still scans every live id. The next `$top` page drops ids on the already-returned side of the cursor before `$skip` and `$top`, so it does not repeat the first rows. |

## November 2026

### Storage

| Item | Summary |
|------|---------|
| **Appended delete records** | `DELETE` appends a record at the end of the file — collection, `_id`, and status `deleted` — and does not rewrite the earlier document. A live read hides that `_id`. Reopen and `reindex` do too. A full `yarexport` (the tail scan) shows the delete record. `$batch` deletes append the same record inside the group, before `group_commit`, and still do not rewrite the earlier document. Update and replace still mark the prior row `updated` after the new version is durable. See [programs.md](programs.md#odata-query-parameters) |
| **Posting lists in `_id` order** | A secondary posting list keeps each live document's `_id` and position in `_id` order, and an update keeps the document's place. A filter on several indexed fields intersects those lists by `_id`. A range joins as the union of its keys when it has at most 64 keys or drives. An `_id` bound trims each list first, so an `_id` cursor page beside an indexed `eq` reads only rows after the cursor, in order, and `$desc` reverses it. A count whose terms all joined reads no document. `$orderby=_id`, ascending or descending, streams with `$top`, and its `$skiptoken` resumes after that `_id` instead of repeating the first page. Opening a file sorts a list only when it is out of order; the query path does not sort. A unique check reads the posting instead of walking the primary map. The file format is unchanged. See [programs.md](programs.md#secondary-indexes) |
| **Compound-key count** | An equality on a compound key counts from its posting list, and a read takes the tightest exact secondary bound. |
| **In-memory indexes** | In-memory indexes are `std::map`, and a write undoes index edits instead of copying `m_index`. |

### Query

| Item | Summary |
|------|---------|
| **`$search`** | `GET /instruments?$search=Bond` keeps a document when any string value at any depth contains the phrase. The comparison is case-sensitive, the same as `contains`. Keys are not searched, and numbers, booleans, nulls, and timestamps are not turned into text. `@odata.*` annotations are not searched. Empty `$search` is 422. The phrase is AND-ed with `$filter` and runs at the same point: after `$compute` and `$apply`, before `$orderby` / `$skip` / `$top` / `$expand` / `$select`. `$count=true` counts those rows. The `$skiptoken` link keeps `$search`. See [odata.md](odata.md) |
| **`$filter` `all`** | `GET /orders?$filter=lines/all(l: l/qty gt 0)` keeps a document only when every array element matches. An empty array matches. A missing property or a non-array does not. `all()` and other bad lambda syntax are 422. Nested `all` shares the 8-deep limit with `any`. See [odata.md](odata.md) |
| **`$filter` string and date functions** | `indexof(name,'Bond') ge 0`, `substring(isin,0,2) eq 'FI'`, `length(name) gt 3`, and `year` / `month` / `day` on a date or timestamp. A missing field or the wrong type compares false. Bad arity or syntax is 422. See [odata.md](odata.md) |
| **`$expand` nested `$select`** | `$expand=instrument($select=symbol)` and `$expand=customer($select=name)` nest the related document with only those properties, plus `_id` when it is not listed. Several names are `$select=name,isin`. The lookup is unchanged (`{singular}_id`, else `{singular}_{UniqueKey}` such as `instrument_isin`). An unknown option, including `$expand=instrument($isin=isin)`, or a bad `$select`, is 422. See [odata.md](odata.md) and [programs.md](programs.md#odata-query-parameters) |
| **`$deltaToken`** | `GET /collection?$deltaToken=` reads from the start of the file. `GET /collection?$deltaToken=<token>` reads records that start at that file offset. The body is `{"value":[...],"deltaToken":"<next>"}`. `value` holds each new or updated document, then `{"_id":N,"@removed":{"reason":"deleted"}}` for a delete record. The next token is the offset to pass on the following call. An empty token is the same as a missing value. A token that is not a record boundary, or is past the end of the file, is 400. Other query options on the same request are 422. See [odata.md](odata.md) and [programs.md](programs.md#odata-query-parameters) |
| **`$apply` multi-key groupby** | `GET /orders?$apply=groupby((country,status),aggregate(amount with sum as Total))` and `groupby((country,status))` group by the tuple of top-level fields. Methods are `sum` / `average` / `min` / `max` and `$count`. A missing property is `null` in that column. An object or array value is 422. An empty set is `[]`. The alias cannot be `_id`. See [odata.md](odata.md) |
| **`$apply` `$count` aggregate** | `GET /orders?$apply=aggregate($count as Total)` and `groupby((status),aggregate($count as Count))` count instances, including rows with no numeric field. An empty set is `[{"Total":0}]`. The alias cannot be `_id`; bad syntax is 422. See [odata.md](odata.md) |
| **`$expand` via unique secondary** | Besides `{singular}_id` → related `_id`, `$expand=singular` resolves `{singular}_{UniqueKey}` against a key listed in that collection's `unique` index config (e.g. `customer_UID` → `customers.UID`, `instrument_isin` → `instruments.isin`). Primary wins when `{singular}_id` is present; non-unique secondaries are not used. See [odata.md](odata.md) and [programs.md](programs.md#odata-query-parameters) |

### HTTP

| Item | Summary |
|------|---------|
| **Native MCP under `/_sse`** | `yardb` serves native MCP at `GET /_sse` and JSON-RPC `POST /_messages/`, under the `_` prefix of the admin routes, so `/messages` is a data collection. A client that names `/sse` moves to `/_sse`. That incompatible path change is why [`v2.0.0`](https://github.com/ruoka/YarDB/releases/tag/v2.0.0) is a major. See [programs.md](programs.md#mcp---cursor--agent-client) |
| **Hyphenated collection names** | A collection name and its route may contain `-`, for example `/settlement-instructions`. |
| **`yarproxy` refuses `Transfer-Encoding`** | As `net::http::server` does, `yarproxy` answers `400` to a request with `Transfer-Encoding` before it buffers or fans out, so bytes it framed by `Content-Length` cannot carry a second request to every replica. |
| **Row `@odata.etag`** | Under `odata=minimalmetadata` or `fullmetadata`, a collection GET names each row's version in `@odata.etag`, stamped under the same lock as the row's body, and a document GET names it as well. It is the value of that document's `ETag` header, so a client that read a page can `PATCH` a row with `If-Match` without reading it again. `$select`, `or` filters and `$batch` GET keep it. Plain JSON is unchanged. See [programs.md](programs.md#2-metadata-in-responses) |
| **`$batch` GET** | `POST /$batch` accepts `get`, compared case-insensitively, as an individual request outside an `atomicityGroup`. A body or an `atomicityGroup` on that GET is `422` and nothing is applied. The URL is a document or a collection read with the same query options as a standalone GET, including `$filter`. The individual status, headers, and body match that GET; the batch stays `200`. `dependsOn` is `424` and the GET is not executed when a dependency failed. A GET does not take the write lock or append a log record. The 8192-character `$filter` guard is unchanged. See [programs.md](programs.md#atomic-batch-post-batch) |

## October 2026

### Storage & tooling

| Item | Summary |
|------|---------|
| **Atomic `$batch`** | `POST /$batch` runs OData 4.01 JSON batches. Requests that share an `atomicityGroup` commit together; a request with no group commits on its own. `dependsOn` names earlier request ids and is `424` when one of them did not succeed. The engine appends `group_begin`, the new document versions, and a `group_commit` that lists tombstones; reopen discards a group with no commit record and finishes tombstones when the commit is durable. One failed request inside a group (including `If-Match`) applies nothing in that group. Nested batches and `/_*` URLs are `422`. The 1 MiB body limit and the data PAT apply to the whole batch. See [programs.md](programs.md#atomic-batch-post-batch) |
| **Unique secondary indexes** | `PUT`/`PATCH /_db/{collection}` accept `unique` alongside `keys` (for example `{"keys":["UID"],"unique":["UID"]}`). A duplicate primitive is `409 Conflict` with `Location` of an existing document; missing values and JSON `null` do not collide. The constraint is restored on reopen, reindex, and `yarimport`, and `$batch` checks it before the group is appended. See [programs.md](programs.md#unique-secondary-indexes) |

## July 2026

### Query

| Item | Summary |
|------|---------|
| **Boolean `not` in `$filter`** | `not status eq 'deleted'`, `not contains(email,'@example')`, De Morgan for `not (A and B)` / `not (A or B)`; precedence `not` > `and` > `or` |
| **`not` vs nested/impossible `$filter`** | `not` no longer rewrites comparisons to `$ne`/`$lte`/… (those also fail on object/array fields and on impossible `$eq`+`$ne` sentinels); evaluates `!match(P)` so `not Customer eq 'x'` and `not (Customer eq 'x' and Customer/Country eq 'y')` return the logically correct documents |
| **Nested/double `not` De Morgan** | `not not status eq '…'` and `not (A and not B)` restore positive comparison branches from `and_negated_selectors` instead of throwing or dropping the inner `not` term |
| **`$filter` OR-branch budget** | AND-over-OR distribution and De Morgan `not` of DNF formulas reject expressions that would exceed 64 OR branches (fail closed) instead of allocating a cartesian explosion that can OOM a single request |
| **`$filter` `not` depth / length budget** | Unary `not` nesting beyond 64 and `$filter` strings longer than 8192 characters are rejected (fail closed) instead of recursing until a single GET can exhaust the request-thread stack |
| **`$apply` groupby/aggregate (v1)** | `GET /orders?$apply=groupby((status),aggregate(amount with sum as Total))` — also `average`/`min`/`max` and whole-set `aggregate(...)`; optional sibling `$filter` after `$apply`; see [odata.md](odata.md) |
| **`$apply` transform pipeline** | Slash-separated `filter(...)` / `compute(...)` / `groupby(...)` / `aggregate(...)` (e.g. `filter(status eq 'active')/groupby((country),aggregate(...))`) |
| **`$compute` query option** | `$compute=Price mul Qty as LineTotal` (`add`/`sub`/`mul`/`div` on top-level numerics); before `$filter`/`$select`/paging; not combinable with `$apply` |
| **`$compute` before `$filter`/`$count`** | `$filter=LineTotal gt 10` (and `$count=true` with that filter) sees aliases from `$compute=… as LineTotal` instead of silently matching only stored fields |
| **`$apply` balanced `filter(...)` / reserved `_id` alias** | Trailing junk after `filter(...)` (e.g. `filter(a eq 1) or (b eq 2)`) is rejected instead of silently matching nothing; compute/aggregate aliases cannot be `_id` |
| **`$apply` then sibling `$filter`** | `$apply=groupby(...)&$filter=Total gt 40` filters the aggregation result (OData Aggregation order) instead of pre-filtering source docs and silently returning `[]` |
| **Same-field AND `$filter`** | `age eq 10 and age gt 5` (and contradictory `status eq 'a' and status eq 'b'`) keep every predicate instead of last-write-wins clobbering earlier constraints |
| **Same-operator range AND** | `age gt 20 and age gt 10` keeps the tighter bound (`$gt:20`) instead of last-write-wins loosening the filter |
| **Same-field `$in` AND** | `status in ('a','b') and status in ('b','c')` intersects membership (`b` only) instead of last-write-wins keeping the second list |
| **Same-field `$ne` AND** | `status ne 'a' and status ne 'b'` unions exclusions (`$nin`) instead of last-write-wins keeping only the second inequality |
| **Multi-op `$count` vs match** | Indexed `$count=true` for AND-merged multi-op field maps (`$eq`+range, `$gt`+`$gte`) falls back to scan+match so count matches GET results |
| **`$orderby` field sort** | Results sort by the named field (`asc`/`desc`); was previously only reversing `_id` walk order via `$desc` |
| **Object field vs scalar `$filter`** | Nested object/array fields no longer match scalar `$eq`/`$ne`/`$gt`/`$in`/`$nin` (and bare `eq` no longer throws); use `Customer/Country` paths for nested documents |
| **Numeric `$filter` vs JSON doubles** | Integer OData literals compare numerically with JSON `number_type` values (`score eq 100` matches `100.0`; `score lt 9` no longer includes `100.0` via variant index order); secondary indexes and `$orderby` use the same ordering |
| **Boolean/null `$filter` literals** | `active eq true` / `eq null` parse as JSON bool/null instead of strings `"true"` / `"null"` |
| **Parent vs nested path AND** | `Customer eq 'Acme' and Customer/Country eq 'USA'` is contradictory (matches nothing) instead of last-write-wins over-including nested documents |

### Storage & tooling

| Item | Summary |
|------|---------|
| **MCP stdio + SSE bridges** | `tools/yardb_mcp.py` (stdio) and `tools/yardb_mcp_sse.py` (Starlette `/sse` + `/messages/`); Cursor config in `.cursor/mcp.json`; smoke via `./tests/mcp/smoke.sh` (`tools_list`, `probes`, `crud`, `filter`, `indexes`, optional `sse`) |
| **MCP SSE bind/Origin harden** | SSE enables MCP DNS-rebinding Host/Origin allowlists and refuses `0.0.0.0`/`::` binds so an unauthenticated PAT-injecting proxy cannot be published |
| **MCP SSE wildcard-alias refuse** | SSE bind policy resolves via `getaddrinfo(AI_PASSIVE)` like `net::is_wildcard_bind_host`, so aliases (`0`, `0.0.0`, `::0`, `0000::`, …) cannot bypass the any-address refuse gate |
| **MCP SSE loopback peer gate** | When `YARDB_MCP_SSE_HOST` is loopback, non-loopback clients are refused — closes `uvicorn … --host 0.0.0.0` Host-spoof of the PAT-injecting CRUD proxy |
| **tester CB MCP** | Bump `deps/tester` for `tools/cb_mcp.py`; YarDB `.cursor/mcp.json` registers `tester-cb` with `CB_SH` → `tools/CB.sh` and default tags `[yardb]` |
| **`index()` populates secondaries before unlock** | Adding a secondary key no longer publishes an empty map that makes `$filter`/read on that field return false-empty results until a separate `reindex()`; existing live rows are indexed under the same exclusive lock |
| **`replace` rejects multi-match selectors** | `engine::replace` returns `conflict` when the selector matches more than one live row instead of tombstoning every match while appending a single successor |
| **Update/replace commit when truncate fails after restore** | If successors are durable, status restore succeeds, but truncating appends fails, update/replace publish the staged index (and re-tombstone priors) instead of reporting failure while reopen would apply the new version |
| **Create/update/replace commit when append truncate fails** | If a durable successor is appended but truncating it on rollback fails (before status markers), create/update/replace publish the staged index (update/replace also tombstone priors) instead of reporting failure while reopen would apply the write |
| **Torn append + truncate failure does not publish** | If the append past `original_size` is incomplete (torn) and truncating it fails, create/update/replace return `rollback_failure` without publishing staged or tombstoning priors — avoids silent data loss when reopen drops the incomplete tail |
| **Multi-update mid-batch torn append aborts** | `update` checks failbit after each append and does not `clear()` away a torn ENOSPC record before writing further successors — prevents tombstoning every prior while reopen truncates at the tear and drops later successors |
| **Multi-status tombstone failbit not masked** | `destroy` / `update` / `replace` status-marker loops no longer `clear()` away a mid-loop write failure before the next seek/write — prevents publishing a successful multi-delete (or update) while some priors remain `created` and resurrect on reopen |
| **Incomplete multi-append neutralize on truncate failure** | When truncate fails after a torn multi-append, complete successors past `original_size` are delete-marked so reopen keeps all priors instead of silently applying a partial update after `rollback_failure` |
| **Destroy re-asserts tombstones after failed status restore** | After a failed/partial status restore, destroy rewrites `deleted` markers before publishing the staged index so partially revived rows cannot resurrect on reopen |
| **PUT honors `If-None-Match`** | Conditional PUT returns `412` when `If-None-Match: *` or a matching ETag would be violated, so create-only clients cannot silently overwrite |
| **`yarexport --live` uses engine** | Live export opens through `engine` so dual-live crash windows export one current document per `_id` (stale pre-images are not resurrected into compaction JSONL) |
| **Dual-live crash recovery** | If a crash leaves two `created` rows for one `_id` (successor appended, prior not yet tombstoned), reopen/reindex supersede the earlier row — drop stale secondary hits and heal the prior status to `updated` |
| **Update/replace commit when status restore fails** | If successors are durable but rollback cannot restore prior rows to `created`, update/replace publish the staged index (durable write won) instead of returning failure while live reads keep serving tombstoned pre-images |
| **Destroy commits when status restore fails** | If delete markers are durable but rollback cannot restore `created`, destroy publishes the staged index (durable delete won) instead of returning failure while reopen drops the documents |
| **`replace` rejects colliding `_id`** | Replacement bodies cannot reuse another live primary key; returns `conflict` like create/update instead of silently orphaning the victim from `_id` lookups |
| **Rollback no longer truncates after failed status restore** | If update/replace/destroy cannot restore prior row statuses during rollback, appends are kept so reopen still finds a live version instead of silently dropping tombstoned documents |
| **UTF-8 document strings in FSON** | json4cpp FAST string codec escapes high-bit bytes so `café` (and similar) no longer corrupt storage or brick reopen; ordinary ASCII stays bit-identical on the wire |
| **Secondary indexes skip object/array values** | `index::insert`/`erase` ignore non-primitive field values so create/reindex/restart cannot throw `bad_variant_access` and brick the database |
| **PUT no longer persists OData annotations** | Response-only `@odata.*` fields are added after `replace`/`create`, matching POST/PATCH — they are not written into stored documents |
| **`replace` preserves history** | Reuses prior metadata so `previous` chains, and marks old live records as `updated` (not `deleted`) |
| **`yarexport` claims history-export lock** | History mode creates exclusive `--file.pid` for the scan (not only refuses an existing lock), so yardb cannot open/append mid-export; `--live` still relies on engine lock ownership |
| **Offline compaction** | `yarexport --live` exports current documents only; new `yarimport` rebuilds a FSON file (preserves `_id` and `_db` indexes). Workflow: stop yardb → live export → import → swap |
| **Safe `yarimport --force`** | Validate JSONL and build a staging sidecar before replacing `--file`; failed `--force` imports no longer delete the existing database |
| **`yarexport` stdout failures** | Exit non-zero when stdout write/flush fails (full disk, broken pipe) so truncated JSONL is not treated as a successful export |
| **Reject duplicate create `_id`** | `engine.create` returns `conflict` when a client-/import-supplied `_id` already exists (HTTP `409`); prevents silent primary-index clobber and secondary-index orphans |
| **Immutable `_id` on update** | `engine.update` rejects `_id` changes (`conflict` / HTTP `409`) |
| **PUT/PATCH zero-match → 404** | After a lost race with concurrent delete, write handlers no longer return `200` with an unstored body |
| **Safer `yarimport` install** | Unique per-pid staging name; refuse when `file.pid` exists; non-`--force` install via hard link (no silent clobber); do not delete `.pid` after swap |

### Security

| Item | Summary |
|------|---------|
| **Admin PAT for `/_*`** | `--admin-pat` / `--admin-pat-file` protect maintenance routes (`/_reindex`, `/_db/...`); data PATs rejected there when admin PATs are configured; without admin PATs, `/_*` still accepts the data PAT |

### Observability

| Item | Summary |
|------|---------|
| **Prometheus `GET /metrics`** | HTTP metrics via `net::http::middleware::metrics_middleware` — `http_requests_total` and `http_request_duration_seconds` labeled by `method`, `status`, `path` (query stripped; digit-only segments → `{id}`), and `scenario` (`X-Metrics-Scenario` or `-`); public with PAT; scrapes not counted; unique series hard-capped (overflow collapses to an all-`_other` label bucket so scenario spam cannot OOM) |
| **OData perf bench** | Manual `tests/perf/bench.sh` seeds growing datasets, times simple/medium/complex OData GETs (client percentiles + `/metrics` scenario deltas); see `tests/perf/README.md` |

### Platform & tooling

| Item | Summary |
|------|---------|
| **`deps/tester` on `main`** | Submodule pinned to `23f77d7` — unified `--jsonl=failures|summary|trace` modes and observer-owned output filtering |

### Safe bind defaults

| Item | Summary |
|------|---------|
| **Default loopback bind** | `yardb` listens on `127.0.0.1` by default |
| **`--bind=<host>`** | Explicit listen address; use `--bind=0.0.0.0` for Docker/devcontainer port forwarding |
| **Public bind policy** | Refuses `0.0.0.0` and `::` without `--pat` / `--pat-file` |
| **Tests** | `tests/yardb/smoke.sh` bind-policy smoke harness |

### Server readiness probes

| Item | Summary |
|------|---------|
| **Lifecycle state** | `rest_api_server` tracks `stopped`, `starting`, `ready`, `draining`, `failed` |
| **`GET /ready`** | `200` + `{}` only when `ready`; otherwise `503` + `{"status":...}` |
| **`GET /health`** | Liveness-only `200` + `{}` while the HTTP stack can respond |
| **Tests** | Readiness and draining probe cases in `yar-httpd.test.c++` |

### Engine reader/writer concurrency

| Item | Summary |
|------|---------|
| **Explicit collection API** | Removed mutable `m_collection`; every engine operation takes `collection` explicitly (`b5cd61d`) |
| **Reader/writer locking** | `std::shared_mutex` with independent `std::ifstream` per read; HTTP layer no longer wraps `lockable<engine>` |
| **Atomic conditional writes** | `write_preconditions` (`If-Match`, `If-Unmodified-Since`) checked under the same exclusive lock as create/update/replace/destroy |
| **Tests** | Concurrent reader and stale-precondition engine tests; `[yardb]` suite at **322 tests and 1178 assertions** |

### Storage, engine & HTTP hardening

| Item | Summary |
|------|---------|
| **Transactional write errors** | Engine writes return `std::expected`; failed writes restore metadata and file size before HTTP reports a structured `500 Internal Server Error` (`d3d9c9d`) |
| **Typed secondary indexes** | Secondary keys preserve `xson::primitive` types, preventing stringification collisions and giving numbers native range ordering (`7ab64d2`) |
| **PATCH semantics** | `PATCH /{collection}/{id}` is update-only and returns `404 Not Found` when missing; `PUT` remains upsert (`ec911f6`) |
| **Request body limit** | Shared `net::http` middleware rejects bodies over 1 MiB with `413 Payload Too Large` (`fc336fc`) |
| **Database locking & recovery** | Engine-owned atomic `.pid` lock; strict startup validation; incomplete tails recover to the last complete record; structural corruption fails closed (`707abd2`) |
| **Tests** | `[yardb]` suite expanded to **318 tests and 1157 assertions** |

### yarproxy

| Item | Summary |
|------|---------|
| **Header forwarding** | `Authorization`, `X-Correlation-ID`, and other end-to-end headers forwarded to backends; `Host` rewritten per replica; hop-by-hop headers stripped |
| **Smoke tests** | `header_forward_auth` (PAT through proxy), `header_forward_correlation` (trace ID in replica logs) |

### Auth & security

| Item | Summary |
|------|---------|
| **Bearer PAT authentication** | `yardb --pat` / `--pat-file`; all routes protected via `net` `authentication_middleware` (`5236cab`) |
| **Hashed PAT storage** | Tokens stored as SHA-256 of full `Authorization` header; `--pat-file` accepts `sha256:<hex>` lines (`48a4ac0`) |

### Observability

| Item | Summary |
|------|---------|
| **`GET /health` liveness probe** | Public when PAT is enabled; reserved collection name; initial `{"status":"ok"}` (`48a4ac0`); body changed to `{}` (`d1bab4b`) |
| **`GET /ready` readiness probe** | Initial `{}` stub (`d1bab4b`); superseded by lifecycle-aware `503` + `{"status":...}` when not `ready` (see **Server readiness probes** above) |
| **`correlation_id` request tracing** | `X-Correlation-ID` middleware; logged on handler entry (`POST_DOCUMENT`, etc.), `HTTP_RESPONSE`, and error paths in `yar-httpd.c++m` |
| **Transport `request_id`** | `net::http::server` per-connection counter on `HTTP_REQUEST` / net `HTTP_RESPONSE` (complements `correlation_id`) |

### CLI smoke tests (CI)

| Harness | Cases / coverage |
|---------|------------------|
| **`tests/yarsh/smoke.sh`** | `crud`, `put`, `patch`, `count`, `top_skip`, `orderby`, `select`, `filter_eq_gt`, `filter_in`, `filter_ne`, `filter_or`, `filter_startswith`, `head`, `if_none_match`, `bad_json`, `auth_required` (health + ready PAT-exempt, `{}` body), `auth_crud` |
| **`tests/yarexport/smoke.sh`** | `export_empty`, `export_seeded`, `missing_file`, `help` |
| **`tests/yarproxy/smoke.sh`** | `no_replicas`, `help`, `proxy_crud`, `write_fanout`, `read_round_robin`, `header_forward_auth`, `header_forward_correlation`; `--replicas=N` |

Earlier July commits: piped yarsh harness (`031d52f`), yarexport JSONL fix + smokes (`7066ee1`), yarproxy smokes (`7ebe299`, `22b8400`), health/ready probes (`d1bab4b`).

### OData `$filter` & query

| Operator / feature | Notes |
|--------------------|-------|
| **`$expand`** | v1 relationship convention: `{singular}_id` → plural collection `_id`; nests related doc or `null` |
| **`$filter` `in`** | `status in ('active','pending')`; yarsh smoke (`420e31b`) |
| **`$filter` `or`** | Multi-branch read merged by `_id`; yarsh smoke (`437007b`) |
| **`$filter` `startswith`** | Index-backed on secondary keys; yarsh smoke (`437007b`) |
| **OData query smokes** | `$top`, `$skip`, `$orderby`, `$select`, `$filter` eq/gt/and (`c283f3f`) |
| **`$filter` `ne`** | xson `$ne` selectors (`e37b8f1`) |
| **Index-backed `startswith`** | Prefix range via `$gte`/`$lt` (`282c7ab`) |
| **Nested paths** | e.g. `Customer/Country eq 'USA'` |
| **Index-only `$count`** | Fast path for simple indexed selectors (`ce75437`) |

### Engine, indexes & tests

- Multivalue secondary indexes; `std::flat_map` collection map
- Expanded `[yardb]` unit tests: index, engine, OData count, and HTTP gaps (`838d033`)
- **`yarsh` REPL**: full body display, resilient bad JSON, `@Authorization` / conditional headers (`ac824c5`)

### Documentation

- **yarproxy** reframed as HTTP fan-out proxy, not replication/HA (`d816a62`, `531b539`)
- **yarsh / yarexport** synced across README and deployment (`961fbb4`)

---

## December 2025

### Platform & tooling

- **Namespace split** — `yar::db::*` vs `yar::http::*`
- **JSONL build/test output** — CB + `test_runner` structured events
- **Structured logging** — JSONL default, RFC 5424 message IDs
- **`net` C++23 modules** — header library → modules
- **Tester conventions** — BDD nesting, `test_case` + `section` refactors
- **C++ naming compliance** — removed `get_`/`set_` prefixes on public API

### OData & HTTP API

- **`GET /$metadata`** — OData 4.01 JSON CSDL ([archive/odata-metadata-plan.md](archive/odata-metadata-plan.md))
- **OData metadata levels** — `minimalmetadata` / `fullmetadata` via `Accept`
- **ETag & conditional requests** — `If-Match`, `If-None-Match`, `Last-Modified`
- **Content negotiation** — `406` for unsupported `Accept`
- **REST CRUD, indexing, OData query** — baseline HTTP API as documented in [programs.md](programs.md)

---

## How to update this file

When something ships to `master`:

1. Add a row or bullet under the current month in the right section.
2. Optionally note the git commit hash for traceability.
3. Keep [programs.md](programs.md) and smoke `--help` case lists in sync for user-facing tools.
4. Do **not** duplicate the full list in [README.md](README.md) — link here instead.