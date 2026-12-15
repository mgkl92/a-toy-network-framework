# M6 HTTP/1.1 wrk report

- Date: 2026-12-14
- Commit: `98e2967` + M6 working tree (HTTP/1.1 server)
- Host: Linux 7.3.6, Intel i5-14600KF, 4 logical CPUs, 7.7 GiB RAM
- Build: Debug, `-Wall -Wextra -Werror`
- Server: `./build/example/httpserver` (2 IO threads)
- Load generator: wrk master built locally from source

```sh
wrk -t4 -c128 -d5s --latency http://127.0.0.1:8080/
```

```text
Running 5s test @ http://127.0.0.1:8080/
  4 threads and 128 connections
  Thread Stats   Avg      Stdev     Max   +/- Stdev
    Latency     3.12ms  630.66us  11.73ms   85.48%
    Req/Sec    10.27k   571.16    11.83k    71.00%
  Latency Distribution
     50%    3.11ms
     75%    3.33ms
     90%    3.58ms
     99%    5.67ms
  204400 requests in 5.01s, 17.93MB read
Requests/sec:  40777.31
Transfer/sec:      3.58MB
```

Loopback single-host smoke numbers, not a CI gate. The wrk binary is not
vendored; build <https://github.com/wg/wrk> or install it to reproduce.

## HTTPS (TLS 1.3)

- Server: `./build/example/httpsserver` (self-signed cert, 2 IO threads)
- Command:

```sh
wrk -t4 -c64 -d5s --latency https://127.0.0.1:8443/
```

```text
Running 5s test @ https://127.0.0.1:8443/
  4 threads and 64 connections
  Thread Stats   Avg      Stdev     Max   +/- Stdev
    Latency     2.29ms    4.23ms  91.20ms   98.53%
    Req/Sec     8.44k     0.98k   10.02k    90.91%
  Latency Distribution
     50%    1.80ms
     75%    1.94ms
     90%    2.23ms
     99%   14.66ms
  167095 requests in 5.01s, 14.50MB read
Requests/sec:  33365.38
Transfer/sec:      2.90MB
```
