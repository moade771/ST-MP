#!/usr/bin/env python3
"""A UDP proxy that behaves like a bad internet connection (for testing).

Clients connect to --listen; packets go on to --to after a delay, and some
get lost. Each client gets its own socket towards the host.

  python tools/netplay/bad_network.py --listen 34770 --to 34760 --ping 80 --jitter 10 --loss 2
"""
import argparse
import heapq
import random
import select
import socket
import time

p = argparse.ArgumentParser()
p.add_argument("--listen", type=int, default=34770)
p.add_argument("--to", type=int, default=34760)
p.add_argument("--ping", type=float, default=80, help="added round trip, ms")
p.add_argument("--jitter", type=float, default=10, help="random extra delay per packet, ms")
p.add_argument("--loss", type=float, default=2, help="lost packets, percent (each way)")
p.add_argument("--seconds", type=float, default=300)
a = p.parse_args()

rng = random.Random(1)
host = ("127.0.0.1", a.to)


def open_socket(port):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", port))
    s.setblocking(False)
    if hasattr(socket, "SIO_UDP_CONNRESET"):
        s.ioctl(socket.SIO_UDP_CONNRESET, False)
    return s


front = open_socket(a.listen)
to_host = {}      # client address -> socket towards the host
client_of = {}    # that socket -> client address
queue = []
serial = 0
end = time.perf_counter() + a.seconds
print(f"proxy {a.listen} -> {a.to}: ping {a.ping} ms, jitter {a.jitter} ms, loss {a.loss}%", flush=True)

while time.perf_counter() < end:
    readable, _, _ = select.select([front, *client_of], [], [], 0.001)
    now = time.perf_counter()
    for s in readable:
        while True:
            try:
                data, source = s.recvfrom(65536)
            except (BlockingIOError, ConnectionResetError):
                break
            if s is front:
                if source not in to_host:
                    out = open_socket(0)
                    to_host[source] = out
                    client_of[out] = source
                out, target = to_host[source], host
            else:
                out, target = front, client_of[s]
            if rng.random() * 100 < a.loss:
                continue
            due = now + (a.ping / 2 + rng.random() * a.jitter) / 1000
            serial += 1
            heapq.heappush(queue, (due, serial, out, target, data))
    now = time.perf_counter()
    while queue and queue[0][0] <= now:
        _, _, out, target, data = heapq.heappop(queue)
        try:
            out.sendto(data, target)
        except OSError:
            pass
