# Benchmarks for epic #1261, stage 4

Compiled with `-c`, today's model against counting by rule
(`JDB_RC_RULE=1` at compile time). Not tests: outside `tests/` so the
parity sweep does not run them (`bench_maps.jdb` takes minutes in the
interpreter, the server waits for `/quit`).

- `bench_numeric.jdb`: typed arithmetic and a typed array, the control
  (no container is counted).
- `bench_maps.jdb`: 200,000 map rows appended to an array, read back with
  FOR EACH, 10,000 of them stored in an index map.
- `bench_http_server.jdb` + `bench_http_client.jdb`: 3000 requests to a
  compiled server on 127.0.0.1:8731; the client runs in the interpreter
  and asks `/quit` at the end. The time is mostly the client's.

```sh
JDB_RC_RULE=1 build/jdBasic.exe -c tools/bench/variant/bench_maps.jdb
JDB_RC_STATS=1 tools/bench/variant/bench_maps.exe
```

`JDB_RC_STATS=1` prints the registry at exit, with `finds` (lookups) and
`rule_pins` (counts nobody gives back: escapes the rule does not cover yet).
