#!/usr/bin/env python3
"""VXI-11 interoperability check with real clients (PyVISA-py and python-vxi11), interface links included.

Against the host server (Firmware: make host; build/host/vxi11_host):
    .venv/bin/python tools/vxi11_check.py
Against a board (instrument answering *IDN?; the simulator-only commands are skipped):
    .venv/bin/python tools/vxi11_check.py 192.168.1.50 --board
An instrument without *IDN? (it answers with a reading): --expect REGEX, e.g. '^[+-][0-9.]+E[+-][0-9]' for an HP 3456A.
SRQ events on a board: --srq-cmd CMD, a command that makes the instrument request service (the simulator's is SRQ);
without it the board run checks only the interrupt channel's set-up.
"""
import argparse
import re
import socket
import struct
import sys
import threading
import time

import pyvisa
import pyvisa_py.protocols.rpc as pv_rpc
import vxi11
import vxi11.rpc as v_rpc

ok = True
good = None


def check(name, cond, detail=""):
    global ok
    ok = ok and bool(cond)
    print(f"{'PASS' if cond else 'FAIL'}  {name}" + (f"  ({detail})" if detail else ""))


def expect_error(fn, code_name):
    try:
        fn()
    except pyvisa.errors.VisaIOError as e:
        return code_name in str(e), str(e).split(":")[0]
    return False, "no error"


def recv_srq(conn, timeout=3.0):
    """one device_intr_srq record from the interrupt channel: its handle, or None"""
    conn.settimeout(timeout)
    buf = b""
    try:
        while len(buf) < 4 or len(buf) < 4 + (struct.unpack(">I", buf[:4])[0] & 0x7FFFFFFF):
            chunk = conn.recv(4096)
            if not chunk:
                return None
            buf += chunk
    except socket.timeout:
        return None
    w = struct.unpack(">11I", buf[4:48])  # xid, CALL, rpcvers, prog, vers, proc, cred (2), verf (2), handle length
    if w[1:6] != (0, 2, 0x0607B1, 1, 30):
        return None
    return buf[48:48 + w[10]]


def check_intr(host, srq_cmd):
    """interrupt channel and device_intr_srq (VXI-11 B.6.82-B.6.95, B.6.110; VXI-11.2 B.4.13-B.4.14)"""
    v = vxi11.Instrument(host, "inst0")
    v.timeout = 3
    v.open()
    c = v.client
    my_ip = c.sock.getsockname()[0]
    lsock = socket.socket()
    lsock.bind((my_ip, 0))
    lsock.listen(1)
    lsock.settimeout(3)
    ip_int = struct.unpack(">I", socket.inet_aton(my_ip))[0]
    port = lsock.getsockname()[1]

    check("create_intr_chan UDP: 8", c.create_intr_chan(ip_int, port, 0x0607B1, 1, 1) == 8)
    check("destroy_intr_chan without one: 6", c.destroy_intr_chan() == 6)
    err = c.create_intr_chan(ip_int, port, 0x0607B1, 1, 0)
    check("create_intr_chan", err == 0, f"error {err}")
    try:
        conn, _ = lsock.accept()
    except socket.timeout:
        check("interrupt channel connects back", False)
        v.close()
        return
    check("interrupt channel connects back", True)
    check("second create_intr_chan: 29", c.create_intr_chan(ip_int, port, 0x0607B1, 1, 0) == 29)
    check("enable_srq bad link: 4", c.device_enable_srq(v.link + 1000, True, b"x") == 4)

    if srq_cmd:
        v.write(srq_cmd)  # requests service while disabled: nothing sent
        time.sleep(0.3)
        check("no event while disabled", recv_srq(conn, 0.5) is None)
        check("enable_srq", c.device_enable_srq(v.link, True, b"chk-handle") == 0)
        got = recv_srq(conn)
        check("SRQ already true at enable: event with the handle", got == b"chk-handle", repr(got))
        stb = v.read_stb()
        check("read_stb shows RQS", stb & 0x40, f"stb {stb:#x}")
        v.write(srq_cmd)
        got = recv_srq(conn)
        check("SRQ edge: event with the handle", got == b"chk-handle", repr(got))
        v.read_stb()
    else:
        check("enable_srq", c.device_enable_srq(v.link, True, b"chk-handle") == 0)

    check("destroy_intr_chan", c.destroy_intr_chan() == 0)
    conn.settimeout(3)
    try:
        closed = conn.recv(16) == b""
    except (socket.timeout, ConnectionResetError):
        closed = False
    check("channel closed by the server", closed)
    check("destroy_intr_chan again: 6", c.destroy_intr_chan() == 6)
    conn.close()
    lsock.close()
    v.close()


def check_abort_close(host):
    """the server closes an abort connection with its core connection (VXI-11 B.4.5)"""
    for used in (True, False):
        v = vxi11.Instrument(host, "inst0")
        v.timeout = 3
        v.open()
        if used:
            v.abort()
            sock = v.abort_client.sock
        else:
            sock = socket.create_connection((host, v.abort_port), 3)
            time.sleep(0.3)  # accepted before the core connection goes
        v.client.sock.shutdown(socket.SHUT_WR)
        sock.settimeout(3)
        t0 = time.time()
        try:
            closed = sock.recv(16) == b""
        except ConnectionResetError:
            closed = True
        except socket.timeout:
            closed = False
        check(f"abort channel {'' if used else '(never used) '}closed with its core connection", closed,
              f"{1000 * (time.time() - t0):.0f} ms")
        sock.close()
        v.client.sock.close()
        v.link = v.client = None


def check_interface(host):
    """interface link (gpib0) and device_docmd, as python-vxi11's InterfaceDevice uses them (VXI-11.2 B.1.3, B.4, B.5)"""
    g = vxi11.InterfaceDevice(host, "gpib0")
    g.timeout = 3
    g.open()  # reads the bus address with docmd bus status
    check("interface link: bus address 0", g._bus_address == 0, f"{g._bus_address}")
    check("bus status: system controller, controller in charge, REN",
          (g.is_system_controller(), g.is_controller_in_charge(), g.test_ren()) == (1, 1, 1))
    code = g.client.device_remote(g.link, 0, 0, 3000)
    check("device_remote on the interface: 8", code == 8, f"error {code}")

    t0 = time.time()
    found = [f for f in g.find_listeners() if isinstance(f, int)]  # send command, ATN false, NDAC
    check("bus scan (send command, ATN, NDAC)", found, f"listeners {found}, {time.time() - t0:.1f} s")
    if found:
        pad = found[0]
        me = g._bus_address
        g.send_command(bytes([0x3F, 0x5F, 0x40 | me, 0x20 | pad]))  # UNL UNT MTA LAD
        check("talker addressed: bus status", (g.is_talker(), g.is_listener()) == (1, 0))
        g.write_raw(b"*IDN?\n")
        g.send_command(bytes([0x3F, 0x5F, 0x20 | me, 0x40 | pad]))  # UNL UNT MLA TAD
        reply = g.read_raw().decode(errors="replace")
        check(f"query through the interface (GPIB {pad})", good(reply), reply.strip())

    # find_listeners leaves its last address listening: a device link must still get through
    v = vxi11.Instrument(host, "inst0")
    v.timeout = 3
    check("device link after a bus scan", good(v.ask("*IDN?")))
    v.close()
    g.send_command(bytes([0x3F, 0x5F]))
    g.send_ifc()
    check("IFC", True)
    g.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("host", nargs="?", default="127.0.0.1")
    ap.add_argument("--pmap-port", type=int, default=111, help="portmapper port, if the server isn't on 111")
    ap.add_argument("--board", action="store_true", help="real instrument: skip the simulator's test commands")
    ap.add_argument("--expect", default=",", help="regex a reply to *IDN? must contain (default: a comma)")
    ap.add_argument("--srq-cmd", help="command that makes the instrument request service (default: SRQ, simulator only)")
    a = ap.parse_args()
    global good
    good = re.compile(a.expect).search
    pv_rpc.PMAP_PORT = a.pmap_port
    v_rpc.PMAP_PORT = a.pmap_port

    # portmapper over UDP, as VISA finders use it
    pm = pv_rpc.UDPPortMapperClient(a.host)
    port = pm.get_port((0x0607AF, 1, pv_rpc.IPPROTO_TCP, 0))
    check("portmapper UDP GETPORT core", port > 0, f"port {port}")
    pm.close()

    rm = pyvisa.ResourceManager("@py")
    res = f"TCPIP::{a.host}::inst0::INSTR"
    inst = rm.open_resource(res, timeout=3000)
    inst.read_termination = "\n"
    inst.write_termination = "\n"

    idn = inst.query("*IDN?")
    check("pyvisa-py *IDN?", good(idn), idn)

    t0 = time.time()
    n = 50
    for _ in range(n):
        inst.query("*IDN?")
    check("pyvisa-py 50 queries", True, f"{1000 * (time.time() - t0) / n:.1f} ms each")

    stb = inst.read_stb()
    check("read_stb", isinstance(stb, int), f"stb {stb}")
    inst.clear()
    check("clear", True)
    inst.assert_trigger()
    check("trigger", True)

    if not a.board:
        inst.chunk_size = 16  # many device_reads per message: REQCNT then END
        blk = inst.query("BLOCK? 200")
        check("long read in 16-byte chunks", len(blk) == 200 and blk.startswith("ABC"), f"{len(blk)} bytes")
        inst.chunk_size = 20 * 1024
        big = inst.query("BLOCK? 254")
        check("read capped at maxRecvSize, client continues", len(big) == 254)
        long_cmd = "X" * 3000 + "?"  # > maxRecvSize: the client splits the write
        got = inst.query(long_cmd)
        check("long write split by the client", got == str(len(long_cmd)), f"instrument counted {got}")

        inst.write("NOANSWER")
        inst.timeout = 500
        hit, code = expect_error(inst.read, "TMO")
        check("read timeout", hit, code)
        inst.timeout = 3000
        check("still works after a timeout", good(inst.query("*IDN?")))

    # gpib0,N resource name
    addr_inst = rm.open_resource(f"TCPIP::{a.host}::gpib0,5::INSTR", timeout=3000) if not a.board else None
    if addr_inst:
        addr_inst.read_termination = "\n"
        check("gpib0,5 link", good(addr_inst.query("*IDN?")))

    # exclusive lock between two sessions
    other = rm.open_resource(res, timeout=1000)
    other.read_termination = "\n"
    inst.lock_excl(timeout=1000)
    hit, code = expect_error(lambda: other.write("*IDN?"), "VI_ERROR")  # pyvisa-py maps code 11 to VI_ERROR_IO
    check("locked against another session (pyvisa-py)", hit, code)
    v2 = vxi11.Instrument(a.host, "inst0")
    try:
        v2.write("*IDN?")
        code = None
    except vxi11.vxi11.Vxi11Exception as e:
        code = e.err
    check("locked: error 11 (python-vxi11)", code == 11, f"error {code}")
    v2.close()
    inst.unlock()
    check("unlocked: other link works", good(other.query("*IDN?")))
    other.close()
    if addr_inst:
        addr_inst.close()
    inst.close()

    # python-vxi11, including the abort channel
    v = vxi11.Instrument(a.host, "inst0")
    v.timeout = 3
    check("python-vxi11 ask", good(v.ask("*IDN?")))
    v.local()   # pyvisa-py's TCPIP sessions don't implement control_ren
    v.remote()
    check("local / remote", True)
    if not a.board:
        v.write("NOANSWER")
        v.timeout = 20
        err = []

        def reader():
            try:
                v.read()
            except Exception as e:  # noqa: BLE001 - any failure is what we expect here
                err.append(e)

        th = threading.Thread(target=reader)
        th.start()
        time.sleep(0.5)
        v.abort()
        th.join(5)
        check("device_abort ends a pending read", (not th.is_alive()) and err, repr(err[0]) if err else "")
        v.timeout = 3
        check("python-vxi11 after abort", good(v.ask("*IDN?")))
    v.close()

    check_abort_close(a.host)
    check_intr(a.host, a.srq_cmd or (None if a.board else "SRQ"))
    check_interface(a.host)

    rm.close()
    print("all passed" if ok else "FAILURES")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
