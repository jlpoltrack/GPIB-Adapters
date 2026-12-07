#!/usr/bin/env python3
"""Prologix NetFinder discovery (UDP 3040) check, with prologix-netfinder's own request and reply parsing.

Against the host server (make host; build/host/vxi11_host -p 11111) or a board on the LAN:
    .venv/bin/python tools/netfinder_check.py [--mac 02:..] [--ip 192.168.1.50]
The broadcast goes out from this machine's address on the default route (--host-ip to pick another). Its own
interface scan is Linux-only (AF_PACKET), so this binds the sockets as its find_all_devices() would.
"""
import argparse
import socket
import sys

from prologix_netfinder.nfutil import discover_devices, format_controller_info


def default_host_ip():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.connect(("192.0.2.1", 9))  # no packet sent: picks the outgoing interface
        return s.getsockname()[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host-ip", default=None)
    ap.add_argument("--iface", help="send the broadcast out of this interface (e.g. en9 for a board cabled to it); "
                    "macOS otherwise sends it out of the primary one")
    ap.add_argument("--mac", help="the adapter's MAC (aa:bb:..); default: any one found")
    ap.add_argument("--ip", help="the address it should report")
    args = ap.parse_args()
    host_ip = args.host_ip or default_host_ip()

    send = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    send.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    send.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    if args.iface:
        if sys.platform == "darwin":
            send.setsockopt(socket.IPPROTO_IP, 25, socket.if_nametoindex(args.iface))  # IP_BOUND_IF
        else:
            send.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, args.iface.encode())
    send.bind((host_ip, 0))
    recv = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    recv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    recv.settimeout(0.1)
    recv.bind(("", send.getsockname()[1]))
    devices = discover_devices(send, recv)

    print(f"from {host_ip}: {len(devices)} found")
    for info in devices.values():
        print(format_controller_info(info))
        print("Name:", info["name"].split(b"\0")[0].decode(errors="replace"))
        print()
    found = [d for d in devices.values() if not args.mac or d["mac_addr"] == args.mac.lower()]
    ok = bool(found) and all(d["mode"].name == "APPLICATION" for d in found)
    if args.ip:
        ok = ok and any(d["ip_addr"] == args.ip for d in found)
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
