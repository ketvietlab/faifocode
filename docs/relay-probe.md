# Relay connection probe

`faifoctl probe` measures the connection from one place to a relay: the phases of an HTTPS
request, and a WebSocket's upgrade, ping round trips and drops. Run it from several places and
compare the reports to see how the path behaves from each. It never talks to the daemon.

The tool has no built-in address. The endpoint, every measured result and every credential stay
outside this public repository; the examples use `relay.example.test`, which does not exist.

## Rules

- **At most one request per second per measuring site.** `--interval` defaults to 1 and the
  command refuses anything below 1 second (exit code 2). With several `--path` options one
  measurement is made per tick, taken in turn, so the total rate is still one per second. A
  measurement never starts before the previous one has ended.
- **Nothing real in the repository.** Do not commit an endpoint's host name, address, provider
  or location, measured reports, or a token: not in code, tests, docs, commit messages or pull
  requests. Reports from real measurements belong in private storage. Tests use loopback
  servers only.
- **The token is not an argument.** `probe ws` reads it from a file (`--token-file`, first
  line) or from an environment variable (`FAIFOCODE_PROBE_TOKEN`, or the one `--token-env`
  names). It is sent only as the `Authorization: Bearer` header of the upgrade request and is
  never printed or written to the report. Without a token the WebSocket probe measures nothing:
  it says why on standard error, writes a `skipped` line to `--output` and exits with 3.
- `--insecure` accepts any certificate. Use it only for a loopback test server.

## Use

```sh
# HTTPS phases of two unauthenticated endpoints, 120 measurements, one per second.
faifoctl probe http --url https://relay.example.test \
    --path /healthz --path /code/login --count 120 \
    --label site-a --output site-a-http.jsonl

# The same, offering h2, and one kept connection to see the application round trip alone.
faifoctl probe http --url https://relay.example.test --path /healthz \
    --http2 --reuse --duration 300 --label site-a

# WebSocket upgrade and ping/pong round trips; the token comes from the environment.
export FAIFOCODE_PROBE_TOKEN="$(cat /path/to/token)"
faifoctl probe ws --url https://relay.example.test --path /socket \
    --duration 300 --label site-a --output site-a-ws.jsonl

# Hold the connection without pinging, longer than the server's 25 s ping, and list its drops.
faifoctl probe ws --url https://relay.example.test --path /socket \
    --idle --duration 900 --token-file /path/to/token --label site-a
```

| Option | Meaning |
| --- | --- |
| `--url` | `https://HOST[:PORT]` or `http://HOST[:PORT]`; required. A path in the URL is a prefix of every request path. |
| `--path` | Request path, repeatable (`http`, default `/`); the socket path for `ws`, exactly one. |
| `--interval` | Seconds between two measurements, default 1, never below 1. |
| `--count`, `--duration` | Stop after this many measurements or seconds; at least one. `--idle` takes `--duration` only. |
| `--timeout` | Seconds before a measurement is a `timeout`, default 10. |
| `--reuse` | `http`: keep one connection; later samples measure the request alone. Without it every sample opens a new connection, so DNS, TCP and TLS are measured each time. |
| `--http2` | `http`: offer `h2` in ALPN. Otherwise only `http/1.1` is offered. |
| `--idle` | `ws`: no pings; record the connection's life and drops. |
| `--token-file`, `--token-env` | `ws`: where the token is read from. |
| `--label` | Free text copied to every line, such as the measuring site. |
| `--output` | File for the JSON lines and the summary. |

Exit codes: 0 done, 1 the output file cannot be written, 2 usage error, 3 WebSocket probe skipped
for lack of a token. Failed measurements are results, not a failed run. The summary also goes
to standard output.

## What is measured

HTTP sample (`kind: "http"`), milliseconds from a monotonic clock:

| Field | Meaning |
| --- | --- |
| `dns_ms` | Name resolution through the system resolver, without Qt's cache. The operating system's own cache can still make repeats fast. |
| `tcp_ms` | TCP connect to the first address. |
| `tls_ms` | TLS handshake (https only). |
| `ttfb_ms` | From writing the request to the first byte of the response (h2: the first HEADERS frame of the stream). |
| `total_ms` | From the start of the sample to the end of the response, handshakes included. |
| `status` | HTTP status; 0 when none arrived, or an h2 status the probe's small HPACK reader cannot decode. |
| `http_version` | `HTTP/1.1` or `h2`, as negotiated. |
| `reused` | The sample used a connection kept from an earlier one; its `dns`, `tcp` and `tls` are null. |

WebSocket events: `ws_open` (`upgrade_ms`: from opening to the upgrade, DNS, TCP and TLS
included; `reconnects`: how many connections came before it), `ws_ping` (`rtt_ms`: ping to
pong) and `ws_drop` (`close_code`, `close_reason`, `held_ms`: how long the connection lived).
Code 1006 means the connection ended without a close frame. After a drop the probe connects
again, at most once per interval. A ping without a pong in time is a `ws_ping` error, not a drop.

A sample that failed has `error`: `timeout`, `reset` (closed or reset before the response was
complete), `refused`, `dns`, `tls`, `network`, `protocol` or `other`; `error_phase` (`dns`,
`tcp`, `tls`, `request`, `response`, `upgrade`) says where it was; `detail` is the library's text.
Phases that were measured before the failure stay in the line.

## Report format

The `--output` file is JSON lines: one object per measurement, in time order, then one `summary`
object. Every object has `v` (format version, 1), `label`, `kind` and, but for the summary and
`skipped`, `seq` and `at` (UTC, ISO 8601 with milliseconds, the start of the measurement).

```json
{"v":1,"label":"site-a","kind":"http","seq":0,"at":"2026-01-01T00:00:00.000Z","path":"/healthz","dns_ms":4.1,"tcp_ms":20.3,"tls_ms":41.8,"ttfb_ms":22.0,"total_ms":90.2,"status":200,"http_version":"h2","reused":false,"error":null}
```

The summary has `mode`, `interval_s`, `elapsed_s` and, per kind (`groups.http`,
`groups.ws_open`, `groups.ws_ping`), `samples`, `errors`, `error_rate`, `errors_by_kind` and
`phases.<name>` with `n`, `min_ms`, `p50_ms`, `p95_ms`, `p99_ms`, `max_ms` and `jitter_ms`.
Percentiles are nearest-rank over the measurements that did not fail; the share of failed ones
(timeouts and resets included) is `error_rate`. `jitter_ms` is the mean absolute difference of
consecutive values of the phase, in measurement order. With several paths, `by_path` repeats
the `http` group per path, which is the figure to compare: `/healthz` ends at the edge, the
login page reaches the application. `probe ws` adds `ws`: `drops`, `reconnects`,
`close_codes` (count per code) and `drop_events`.

To combine sites, concatenate the files and group by `label` and `kind`; sum `drops` and
`errors`, and take percentiles over the sample lines rather than averaging the summaries'.

## Limits

- The HTTP client is a measuring tool: HTTP/1.1 and a minimal h2 (one stream at a time, no
  response body kept, no HTTP/3). It does not follow redirects. A response above 4 MiB is a
  `protocol` error.
- Only the first address a name resolves to is used.
- Pings and pongs of the WebSocket are handled by Qt; the server's own pings are answered but
  not recorded.
- The `Authorization: Bearer` header is an assumption about how the relay accepts a credential;
  the relay's actual WebSocket authentication is not described in this repository.

Tests: `faifocode_relay_probe_tests` (see [testing](testing.md)).
