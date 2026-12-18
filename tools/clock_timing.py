#!/usr/bin/env python3
"""Measure how evenly everscore clock updates arrive on a receiving machine.

Quit everscore on this machine first (this needs UDP port 54545), then run:

    python3 clock_timing.py

It listens like an everscore receiver -- including asking the sender for
direct updates -- and prints the gap between updates and the clock value,
counting only the first copy of each update (senders send several). Ctrl-C
prints a summary: mean and spread of the gaps, and how many updates never
arrived.
"""
import json
import socket
import statistics
import time

PORT = 54545
SUBSCRIBE = json.dumps(["everscore-subscribe", 1]).encode()

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("", PORT))
s.settimeout(0.5)

last = None
sender = None
asked = 0.0
seen = set()
top = -1
missing = 0
gaps = []
print("listening on UDP", PORT, "- Ctrl-C for the summary")
try:
    while True:
        if sender and time.time() - asked > 2:
            s.sendto(SUBSCRIBE, (sender, PORT))
            asked = time.time()
        try:
            data, addr = s.recvfrom(9000)
        except socket.timeout:
            continue
        now = time.time()
        try:
            p = json.loads(data)
            key = (p["session_id"], p["seq"])
        except (ValueError, KeyError, TypeError):
            continue
        if sender is None:
            sender = addr[0]
            print("following sender", sender)
        if addr[0] != sender or key in seen or key[1] <= top:
            continue
        seen.add(key)
        if top >= 0:
            missing += max(0, key[1] - top - 1)
        top = key[1]
        gap = (now - last) * 1000 if last else 0
        if last:
            gaps.append(gap)
        last = now
        print(f"{gap:6.0f} ms   clock {p.get('clock', '?')}")
except KeyboardInterrupt:
    if gaps:
        print(f"\n{len(gaps)} updates, gap mean {statistics.mean(gaps):.0f} ms, "
              f"stdev {statistics.pstdev(gaps):.0f} ms, max {max(gaps):.0f} ms, "
              f"missing {missing}")
