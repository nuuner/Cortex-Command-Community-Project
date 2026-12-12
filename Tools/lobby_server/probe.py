"""Checks a deployed lobby server: does it see the same public address STUN does, and can it reach a player first?

    probe.py HOST:PORT [--join-test]

Standard library only. Contacts HOST:PORT and, for non-loopback servers, stun.l.google.com:19302.
"""
import os
import socket
import struct
import sys

STUN = ("stun.l.google.com", 19302)
COOKIE = 0x2112A442
TIMEOUT = 3.0


def fail(msg):
    print(msg)
    sys.exit(1)


def pad(text, size):
    return text.encode().ljust(size, b" ")


def recv(sock, want):
    """Next datagram whose first bytes are `want`, or None after the timeout."""
    sock.settimeout(TIMEOUT)
    while True:
        try:
            data, _ = sock.recvfrom(2048)
        except socket.timeout:
            return None
        if data.startswith(want):
            return data


def local_ip(server):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.connect(server)  # no packet is sent; this only picks the outgoing interface
    ip = s.getsockname()[0]
    s.close()
    return ip


def stun_address(sock):
    try:
        stun = socket.getaddrinfo(*STUN, socket.AF_INET, socket.SOCK_DGRAM)[0][4]
    except socket.gaierror:
        return None
    txid = os.urandom(12)
    try:
        sock.sendto(struct.pack(">HHI", 0x0001, 0, COOKIE) + txid, stun)
    except OSError:
        return None
    sock.settimeout(TIMEOUT)
    while True:
        try:
            data, _ = sock.recvfrom(2048)
        except socket.timeout:
            return None
        if len(data) >= 20 and data[:2] == b"\x01\x01" and data[8:20] == txid:
            break
    pos = 20
    while pos + 4 <= len(data):
        kind, size = struct.unpack(">HH", data[pos : pos + 4])
        body = data[pos + 4 : pos + 4 + size]
        if kind == 0x0020 and size >= 8 and body[1] == 1:  # XOR-MAPPED-ADDRESS, IPv4
            port = struct.unpack(">H", body[2:4])[0] ^ (COOKIE >> 16)
            ip = struct.unpack(">I", body[4:8])[0] ^ COOKIE
            return f"{socket.inet_ntoa(struct.pack('>I', ip))}:{port}"
        pos += 4 + (size + 3) // 4 * 4
    return None


def join_test(a, server, ip):
    b = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    b.bind(("", 0))
    lan = lambda s: f"{ip}:{s.getsockname()[1]}"
    b.sendto(pad(f"CCO2 host\n-\nprivate\nprobe\nprobe\nprobe\nprobe\n0\n1\n2\n{lan(b)}\n1\n-\n-", 300), server)
    hosted = recv(b, b"CCO2 hosted\n")
    if not hosted:
        fail("join test: no answer to host")
    code, secret = hosted.decode().rstrip().split("\n")[1:3]
    a.sendto(pad(f"CCO2 join\n{code}\n{lan(a)}\nprobe", 300), server)
    got = recv(b, b"CCO2 peer\n") is not None
    print("peer notice received" if got else "peer notice NOT received")
    b.sendto(pad(f"CCO2 unhost\n{secret}\n2", 64), server)
    b.close()


def main():
    args = [x for x in sys.argv[1:] if x != "--join-test"]
    if len(args) != 1 or ":" not in args[0]:
        fail("usage: probe.py HOST:PORT [--join-test]")
    host, port = args[0].rsplit(":", 1)
    try:
        server = socket.getaddrinfo(host, int(port), socket.AF_INET, socket.SOCK_DGRAM)[0][4]
    except (socket.gaierror, ValueError):
        fail(f"cannot resolve {args[0]} as an IPv4 address")
    a = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    a.bind(("", 0))
    a.sendto(pad("CCO2 whoami", 64), server)
    reply = recv(a, b"CCO2 youare\n")
    if not reply:
        fail(f"no answer from {args[0]} within {TIMEOUT:.0f} s (server down, or UDP blocked)")
    seen = reply.decode().rstrip().split("\n")[1]
    print(f"lobby server saw: {seen}")
    if not server[0].startswith("127."):
        stun = stun_address(a)
        if stun is None:
            print("STUN: no answer")
        else:
            print(f"STUN saw: {stun}")
            print("MATCH" if stun == seen else "DIFFERENT")
    if "--join-test" in sys.argv:
        join_test(a, server, local_ip(server))


try:
    main()
except (OSError, OverflowError) as e:
    fail(f"probe failed: {e}")
