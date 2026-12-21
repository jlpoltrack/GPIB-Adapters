# VXI-11 conformance checklist

gpib-core's VXI-11 server (`src/vxi11.c`, `src/vxi11_lwip.c`, bus sequences in `src/gpib_bus.c`), as LANGPIB-WCH
runs it: a VXI-11.2 LAN/GPIB gateway that also takes `inst0` for the instrument found at start-up.

Checked rule by rule on 2026-12-07 against VXI-11 rev 1.0 ("V11"), VXI-11.2 draft 0.3 ("V11.2"), VXI-11.3
("V11.3"), IVI VPP-4.3 (VISA) and the Keysight E5810B user's guide. The specs are public but not kept in this repo:
put local copies in `docs/specs/` (git-ignored). Regression tests: `test/test_vxi11.c` (`test_conformance` holds the
findings of this check), interoperability: `tools/vxi11_check.py`.

Status: **ok**; **open** (not done, see the end); **n.a.**; **ok?** (fits the VXI text; judging it needs the IEEE
488.2 text, which we don't have).

## VXI-11: protocol, connections, behaviour (B.1-B.5)

| Rule | Requirement | Status | Note |
|---|---|---|---|
| B.1.1-B.1.3 | Ethernet, TCP, ONC RPC + XDR | ok | Multi-fragment records accepted |
| B.1.4 | Portmapper | ok | TCP and UDP 111: NULL, GETPORT (also for itself), DUMP (`rpcinfo -p`) |
| B.1.5, B.2.1 | Every call implemented; core, abort and interrupt channels | ok | |
| B.2.2-B.2.4 | In-order calls, reply after the action, I/O serialised | ok | One call per connection at a time; one VXI-11 job on the bus. Calls are serialised, messages aren't: while one link's is half read or written, other links' calls run in between (B.4.1, B.4.2: exclusive use takes a lock; until v0.4.0 they waited, up to error 15). USBTMC, raw 5025 and Prologix do wait for it. A call queued behind another link's counts the wait in its io_timeout |
| B.2.5, B.2.7, B.2.8 | Abort channel; one abort port; core works without it | ok | |
| B.2.6, B.2.9, B.2.10, B.3.1 | Interrupt channel | ok | Opened by create_intr_chan (an outgoing TCP connection), one per core connection, shared by its links; device_intr_srq goes out one-way, also in the middle of a call (Perm B.3.1) |
| Rec B.4.1, B.4.2, B.4.1 | Several servers, several links per device | ok | 6 TCP connections for portmapper, core and abort together |
| B.4.2, Obs B.4.5 | At least io_timeout for I/O; lock wait not counted | ok | An infinite io_timeout (>= 0x40000000, 12 days: nearer 2^31 the deadline arithmetic would wrap) is 120 s, as on the E5810; io_timeout 0 answers 15 without touching the bus (Perm B.4.1: does not block); io_timeout starts when the lock is held; enforced also while queued behind another front end (500 ms grace); settling delays (SDC 150 ms, GTL 100 ms) not counted |
| B.4.3 | At least lock_timeout; 0 fails at once | ok | lock_timeout >= 0x40000000 waits forever |
| B.4.5 | Closed core connection frees links, locks, channels | ok | Links, locks, job, interrupt channel and abort connection (until v0.4.0 that stayed open). Its device_abort calls show which core connection an abort connection belongs to; before the first one it counts for every core connection from the same address that had a link when it opened, and closes with the last of them (so one never used, from a client with several core connections, can outlive its own). python-vxi11 keeps its abort connection over `close()` and `open()`, so its next `abort()` fails (set `abort_client = None` after `close()`) |
| Rec B.4.3 | Detect dead clients | ok | TCP keepalive after 30 s idle, 3 probes 5 s apart: a vanished client's links, locks and bus hold go in ~45 s (the E5810 waits 7200 s; lwIP's default is 2 h 11 min) |

## VXI-11: the calls (B.6)

| Rule | Requirement | Status | Note |
|---|---|---|---|
| B.6.1-B.6.2 | Program, version, procedure numbers | ok | NULL procedure on all three programs |
| B.6.3-B.6.6 | create_link: unique lid (never 0), maxRecvSize 1024, abort port; 9 when out of links | ok | 16 links shared by all connections |
| B.6.7 | Lock wait up to lock_timeout, else 11 and no link | ok | |
| B.6.8, Obs B.6.2 | create_link doesn't touch the device; can't be aborted | ok | |
| Table B.4 | Errors 1, 3, 9, 11, 21 | ok | 21 for addresses that can't exist (pad > 30, sad > 30, or the adapter's own: 0 unless docmd set another); 3 for unknown names and SAD 7-30 |
| B.6.9-B.6.12 | destroy_link frees link, lock, bus; 4 for unknown lid | ok / open | A link mid-message is unaddressed (UNL/UNT), which B.6.11 doesn't foresee |
| B.6.13-B.6.14, Obs B.6.6 | write, END on the last byte; length 0 does nothing | ok | |
| B.6.15-B.6.22 | write: 4, 5 (over maxRecvSize, connection kept), waitlock, 11, 15, 23, size, 17 | ok | |
| B.6.23 | read ends on END, requestSize (0: no bus action), term char, full buffer | ok | |
| B.6.24-B.6.30 | read errors and partial data | ok | |
| B.6.31-B.6.38 | readstb | ok | Serial poll as a priority job with its own job slot |
| B.6.39-B.6.46 | trigger | ok | MTA, UNL, LAD, GET, UNL |
| B.6.47-B.6.54 | clear | ok | MTA, UNL, LAD, SDC, UNL, 150 ms |
| B.6.55-B.6.62 | remote | ok | SET RWLS: REN (after 100 ms false), MTA, UNL, LAD, LLO, UNL (LLO missing before 2026-12-20, found by hb020/ieee488_device) |
| B.6.63-B.6.70 | local | ok | MTA, UNL, LAD, GTL, 100 ms, UNL |
| B.6.71-B.6.77 | lock: 11 if this link has it; waitlock; abortable; freed with the connection | ok | Taking a lock ends another link's message left open on that device |
| B.6.78-B.6.81 | unlock: 0, 4, 12 | ok | |
| B.6.82-B.6.92 | create/destroy_intr_chan | ok | TCP only: 8 for UDP, other families, a progNum other than 0x0607B1 or a progVers other than 1; 29 if one exists; 6 if the connection fails or takes over 3 s (also for hostAddr 0 or port 0); the connection goes to the client's own address whatever hostAddr says (no connections to other hosts on a client's word; also suits multi-homed clients); destroy 0, or 6 with none (also once the client closed it) |
| B.6.93-B.6.95 | enable_srq | ok | Enable flag and handle (up to 40 bytes, longer is GARBAGE_ARGS) per link, kept with or without a channel (Obs B.6.21); 4 for a bad lid; locks don't matter |
| B.6.96-B.6.105 | docmd: 4, 8 for unsupported cmd, byte order, lock wait, 15, 17, 23 | ok | Values in data_in and data_out in the client's byte order (network_order true: big-endian), for datasize 2 and 4; lock and timeouts as for the other calls |
| B.6.106-B.6.109 | abort: in-progress call ends with 23 after the abort reply; 4 for a bad lid | ok | |
| B.6.110-B.6.111 | device_intr_srq | ok | Only for enabled links with a channel, with the handle as received; lost if the client's TCP window is full (one-way, no retry) |

## VXI-11.2: the IEEE 488.1 gateway

| Rule | Requirement | Status | Note |
|---|---|---|---|
| B.1, B.2 | IEEE 488.1, IEEE 488.2 §15 controller, T5-T8 / L3-L4 | ok? | IFC at power-on, 120 µs IFC pulse, REN |
| B.3, Rec B.1 | Reply after the action; several servers | ok | |
| B.4, Rec B.2 | At least 14 links per server | ok, note | 16 in total, shared: a second client may get fewer than 14 |
| B.5 | REN true after power-on | ok | Auto-ID drops REN for 100 ms once |
| B.1.1, B.1.4 | `<intf>[,pad[,sad]]` device links | ok | `gpib0`, `gpib`, `hpibN`, `inst0`, or the name set with `net vxi` (as the E5810's configurable name) |
| B.1.2 | gpib0 the first interface, gpibN others | ok | gpibN with N >= 1 refused (3) |
| B.1.3 | Interface name alone: a link to the interface | ok | `gpib0`, `gpib`, `hpib`/`hpibN` or the `net vxi` name; `inst0` alone stays the instrument. Its lock keeps out other interface links only |
| B.4.2, B.4.4 | Interface write = SEND DATA BYTES, read = RECEIVE RESPONSE MESSAGE | ok? | No addressing; END on the last byte as asked |
| B.4.6, B.4.8 | Interface clear = DCL (all), trigger = GET to the instruments addressed | ok? | DCL followed by 150 ms, as SDC; GET alone (group trigger: address the listeners with send command first) |
| B.4.10, B.4.12, B.4.17 | Interface remote, local, readstb: 8 | ok | |
| B.5.1, B.5.3 | Table B.1 commands only (else 8); other data_in lengths or datasizes: 5, no action | ok | Also 5 for bus status other than 1-8 |
| B.5.5 | Send command (up to 128 bytes, with ATN), data_out = data_in | ok? | One with TCT answers 17 and sends nothing, as pass control. The commands sent are followed to know who is addressed; while an instrument is, USBTMC, raw 5025 and Prologix wait (as for an open message). Other VXI-11 links aren't held off (their calls re-address the bus, as on an E5810), and a serial poll ends it. docmd also gets through while a device link has left a message open, so a client can always unaddress or clear the bus |
| B.5.6, table B.2 | Bus status | ok | REN, SRQ and NDAC read now; system controller and controller in charge always 1; talker and listener from the commands sent; the bus address |
| B.5.7, B.5.8 | ATN, REN control | ok | ATN set as a bus job; true lasts until the next bus job, which sets it as it needs (the unplug check leaves it alone). REN false lasts for later VXI-11 calls until device_remote or REN true (other front ends may set it) |
| B.5.9 | Pass control | open | Answers 17 without bus action: the firmware can't take control back |
| B.5.10 | Bus address 0-30, else 5 | ok | Used in all addressing until reset, by every front end; a device link to it is refused (21) |
| B.5.11 | IFC, empty data_out | ok | Ends any addressing left |
| B.3.1-B.3.4 | Link, lock and abort handled in the gateway | ok | Aborting a running job resets the bus with IFC |
| B.4.1, B.4.3 | write = SEND, read = RECEIVE | ok? | UNT, MTA, UNL, LAD; UNL, MLA, TAD |
| B.4.5, B.4.7, B.4.9, B.4.11, B.4.16 | clear, trigger, remote, local, readstb as IEEE 488.2 sequences | ok | 488.2 16.2.9.1, .19.1, .12, .10.1 (each SEND SETUP: MTA, UNL, LAD), .18 (UNL, MLA, SPE, TAD, byte, SPD, UNT); the trailing UNL is allowed ("DIO lines may be left in any state"). The MTA untalks a talker another link left addressed |
| B.4.13-B.4.15 | SRQ to the client | ok | On the SRQ line's FALSE to TRUE edge (polled each main-loop pass), also an edge another front end's serial poll cleared between two passes (`gpib_rqs_count()`; not the poll that clears an SRQ already reported, which a slow instrument drops before the poll ends), when a link is enabled (from disabled) while SRQ is already true; nothing else (B.4.15), so no event when a channel comes up with SRQ already true (v0.4.0 sent one), nor for a new handle on a link already enabled. An SRQ that a poll clears and the instrument raises again within one main-loop pass is not reported (counting it would send duplicates for instruments slow to drop SRQ) |
| B.5.2 | docmd on a device link: 8 | ok | |

## VXI-11.3 (the `inst0` alias)

`inst0` is a 488.1/488.2 instrument behind the gateway: the instrument meets V11.3's instrument rules or not. Server
side: `inst0` recognised (`instN`, N >= 1, refused), readstb clears rsv (a serial poll does), docmd 8, remote/local
as above. Until the instrument search ends, `inst0` is refused (3) and other calls wait for the bus.

## What clients rely on (VPP-4.3, E5810)

- `TCPIP::host::INSTR` means `inst0`; VISA uses VXI-11 for names starting `gpib`, `inst` or `vxi`, and with no name
  tries VXI-11 before HiSLIP (VPP-4.3 4.3.7, 4.3.8, 5.1.31).
- VISA must support SRQ events on TCP/IP sessions (5.1.54): over VXI-11 only the interrupt channel delivers them.
  pyvisa-py doesn't use it (no events on TCP/IP); `tools/vxi11_check.py` plays the client side with python-vxi11's
  raw calls. The client reads the status byte with device_readstb, which clears RQS. USBTMC (LANGPIB-WCH's USB side)
  serial-polls SRQ by itself while it was the bus's last user, often before VXI-11 sees the line: a VXI-11 client
  still gets its event (an RQS poll counts as an edge), but its readstb finds RQS already cleared (board 1,
  2026-12-07).
- `viGpibControlREN` maps to device_remote / device_local (6.5.6, Obs 6.5.1).
- Exclusive locks only; VISA keeps shared locks on the PC (§3.6.1.6). VXI-11 locks don't keep out USBTMC, raw 5025
  or Prologix here.
- The E5810 allows 16 client connections and caps an infinite I/O timeout at its own setting (120 s by default);
  here 6 connections, and io_timeout >= 0x40000000 (pyvisa-py's `timeout=None`) becomes 120 s too, so a read from
  a silent instrument can't hold the bus for every front end.

## Open

1. Pass control (V11.2 B.5.9): refused with 17. Interface links and docmd are checked on the simulated bus and
   with python-vxi11's InterfaceDevice; a vendor driver (Keysight Connection Expert's remote GPIB interface) not yet.
2. Secondary addresses 7-30 (gpib-core's address byte holds 0-6).
3. Judgment call: destroy_link of a link mid-message unaddresses the instrument (B.6.11).
4. Owner decisions: links per connection rather than in total; more connections.
5. The interrupt channel with a VISA that uses it (NI or Keysight on Windows) and a real instrument's SRQ.
6. IEEE 488.2-1992 (now in `docs/specs/`): the B.4.5-B.4.16 sequences are settled (2026-12-20); still to check:
   whether the extra UNT before MTA and the UNL/UNT after an END write are allowed (16.2.4), and §15's power-on
   IFC and handshake timeout.
