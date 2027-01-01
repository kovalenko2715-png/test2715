# HTTP Client, Server and APIs

`pkg/http` (package/namespace `http`) provides HTTP/1.1, HTTP/2, SSE, and WebSocket support.
Separate sibling packages need their own `Dep` entry: `pkg/http/h3` (`http.h3`, HTTP/3 over
`pkg/quic`) and `pkg/http/tls` (`http.tls`, pure-Blood `http.tls.Live` bridge onto `pkg/tls/io` and
`pkg/tls`, zero FFI).

## Client (`http.Client`)

`http.Client` is a `shareable` service. Callers declare `needs { http.Client }` and handle
`fails { http.ClientError }`:

- Calls: `Client.get(url, options = RequestOptions {})`, `Client.post(url, move body, options)`,
  `put`, `patch`, `delete`, `head`, `Client.execute(req: ClientRequest) -> ClientResponse`,
  `Client.open(req) -> OpenedResponse` (streaming with `read_body`/`close_body`), and
  `Client.execute_all(reqs, max_in_flight) -> Vec<Result<ClientResponse, ClientError>>` (returns
  per-request results instead of failing).
- `ClientRequest`: `.new(method, url)` or `.get/post/put/patch/delete/head(url)`; builders
  `.with_header`, `.with_added_header`, `.with_bearer`, `.with_options`
  (`fails { InvalidHeader }`), `.with_json_body`, `.with_text_body`, `.with_bytes_body`,
  `.with_timeout`, `.with_max_response_bytes`.
- `ClientResponse`: `.status` (`u16`), `.is_ok()`, `.filter_status_ok(move r)`
  (`fails { ClientError }`), `.bytes() -> [u8]`, `.text() -> str` and `.json<T: std.Json>() -> T`
  (both `fails { ClientError }`),
  `.header(name) -> Option<str>`.
- `ClientHeaders`: `.new`, `.len`, `.contains`, `.get`, `.get_bytes`, `.get_all`, `.entries`,
  `.append`, `.set`, `.remove`. URLs use `http.Url`, `http.Scheme`, and `http.BadUrl`.
- `ClientError`: `.Request { method, url, kind }` or `.Response { method, url, status, headers, body, kind }`,
  with `.status()` and `.describe()`.

## Client layers and transport

- Base layers: `http.Client.Live` (needs `std.sys.{Net, Clock, Poll, Random, TlsRoots}`,
  `http.HostLookup`, `std.tasks.Tasks`, `tls.Tls`), `ClientFetch(config: ClientFetchConfig)`
  (same without `Tasks`; also provides `ClientFetchCtrl`), `Client.Reactor(config)` (same needs as
  `Live`; also provides `ClientReactorCtrl`), and
  `http.Client.Stub(move config: ClientStubConfig)` (also provides `ClientStubCtrl`).
- Wrapping layers (`needs { Client }`, stacked left-to-right in `provide`):
  `http.Client.BaseUrl(move base)`, `DefaultHeader(move name, move value)`, `Bearer(move token)`,
  `Decompress(max_bytes)` / `DecompressWith(config)`, `Redirects(config)`, plus `Cookies(jar)`
  and `Retry(move config)` (both also need `std.sys.Clock`).
- DNS (`http.HostLookup`): `http.DnsLookup`, `http.LiteralLookup`, `HostLookup.Cached(ttl_ns)`.
- TLS: provide a `tls.Tls` layer: `tls.awslc.Sys, tls.awslc.Live` (from package `tls.awslc`,
  `allow_ffi: true`), `tls.Unaudited`, or `tls.Disabled`.

## Server, routing and `@derive(http.Api)`

- `http.App` service: `fn routes(mut b: RouterBuilder) fails { RouteConflict }` and
  `fn handle(mut req: Request) -> Response`. `compile_app()` builds an immutable `Router`;
  `dispatch(router, mut req)` runs one request.
- Entrypoints (need `App, std.sys.Net, std.sys.Poll, std.sys.Clock`;
  `fails { std.sys.IoError, RouteConflict }`): `serve(port)`, `serve_with(port, options, on_tick)`,
  `serve_on(listener, options, on_tick)`, and `serve_on_signals(...)` (also needs
  `std.sys.Signals`). Lower-level `serve_exchange` and
  `BoundServer.bind(move config) -> (BoundServer, ServerHandle)` run over `Exchange`, `Ticker`,
  `SseHub`, `WorkerLane`, and `PipeLane` (`.run`, `.run_on_signals`, `.run_unix`, `.run_tls`;
  `ServerHandle` exposes `addr`, `port`, `reload`, `shutdown`, `wait`).
- `Request`: `.method`, `.path`, `.query`, `.header`, `.bearer`, `.param`, `.route_id`,
  `.route_pattern`, `.body_bytes`, `.json<T>` (`fails { Answered }`).
- `Response`: `.ok(move text)`, `.text(status, move text)`, `.json<T>(status, value)`,
  `.bytes(status, move bytes)`, `.status(status)`, `.empty(status)`, `.no_content()`,
  `.wrong_method(allow)`, `.html(...)`, `.status_problem(...)`, and `.with_header`,
  `.with_added_header`, `.with_content_type`, `.with_headers(move r, move buf)`.
- `@derive(http.Api)`: annotate with `@http.get/post/put/patch/delete/head/options/mount` and
  operation-level binding attributes on the `fn` (`@http.query_params`, `query_struct`, `headers`, `cookies`, `body`, `form`,
  `raw_body`, `request`) to generate `{T}.Http.Client`, `.Routes`, `.Route`, `.Url`,
  `.contract() -> ApiContract`, and `layer {T}.Http.App: http.App`.
- Helpers: `CorsConfig`, `ProblemDetails`/`ProblemPolicy`, `serve_file`, `http.Form`, `http.Cookie`.

## Streaming, WebSocket, H2/H3 and testing

- Streaming & SSE: `HttpStream.{open, open_tls, open_fd, next_chunk, next_sse, close}`,
  `SseParser`/`SseEvent`, `SseHub.Memory`, `Reactor.push_sse`.
- WebSocket: `WsClient.connect`, `WsConn.connect`, `WsMessage`/`WsEvent`/`WsError`, `WsFrame`.
- HTTP/2 & HTTP/3: `H2Conn.open`, `H2Socket.{connect, accept}`; `http.h3.Client.{connect, request}`
  and `http.h3.Server.{bind, send_response}`.
- Testing without sockets: `http.Client.Stub` for callers, `http.call` for `App`, and
  `TestServer.{new, call, get, post_json}` with `TestReq`/`TestRes` for `Exchange`.

See also: `blood guide effects`, `blood guide resilience`, `blood guide telemetry`.
