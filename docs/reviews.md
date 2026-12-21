# Code reviews

A pre-release code review covers the changes since the last one; the next review starts at the "up to" commit.

| Date | Range | Reviewer | Result |
|---|---|---|---|
| 2026-12-07 | v0.3.0 .. 2a4b127 (`pre-squash-2026-12-07` tag; firmware and tools, not Enclosure/Hardware) | Claude Fable | No blocker. Fixed: a device link's clear, trigger, local or remote took an interface link's bus hold over and left the bus stuck; a `net vxi` name starting `gpib`/`hpib` never matched; io_timeout just below 2^31 expired at once; taking a lock aborted another link's chunk in flight; docmd ATN true was released by the unplug check; a vanished VXI-11 client is dropped after ~45 s (keepalive; was 2 h 11 min); the interrupt channel connects only to the client's own address; send command with TCT is refused; SRQ already true when the channel comes up after enable_srq is reported; an unknown `autoid` form value gets its own message; stale docs. Left open: below |
| 2026-12-21 | v0.4.0 .. 57fbc2b (`pre-squash-2026-12-21` tag; firmware, web flasher and tools, not Enclosure/Hardware) | Claude Fable | One blocker, fixed: a web connection closed during a `/bus` action left it running for good (page "busy" for all, and a cut-off read could hold the bus from every front end); `http_release()` now gives it up. Also fixed: address fields cut to 3 characters (`0012` became 1); a web query let other front ends' jobs in between its write and read; the web flasher didn't know Quiet; REN's 100 ms wait didn't count toward a job's deadline; web jobs didn't set REN; a busy scan waited 5 s per instrument; 640-byte form limit; `X-Frame-Options: DENY`; a dead branch in `vxi11.c`; docs claimed the web tools wait for VXI-11 locks and that Quiet sends nothing. VXI-11 conformance commits, web flasher and USB update tools found sound. Left open: below |

## Open from the 2026-12-21 review

- **Web tools and VXI-11 locks:** `/bus` doesn't see device locks (they live in `vxi11.c`); documented instead of
  refusing a locked address, as the page is a bench tool. A scan's `*IDN?` can still interleave with another
  program's message between that program's jobs.
- **Quiet keeps the power-up IFC** (`gpib_init()`): IFC is the controller's normal start and harmless so far; no
  instrument was seen to mind it.

## Open from the 2026-12-07 review

- **pbuf pool:** a client that pipelines many small TCP segments while its call waits on the bus can hold all 16 pool
  pbufs and stall the network until the call ends (`vxi11_lwip.c`, `sockets_lwip.c`; predates v0.3.0). Not fixed:
  copying the chain into one buffer moves the load to the 16 KB heap that outgoing segments need, and the client can
  pin pbufs again after the copy; a real fix needs a per-connection receive buffer. Normal clients wait for each reply.
- **Full VXI-11 connections:** with all 6 taken, a new client is refused; the oldest idle one isn't dropped (that
  would cut a live client holding a lock). The ~45 s keepalive now frees dead ones.
- **SRQ raised again within one main-loop pass after a poll:** not reported; counting it would send duplicate events
  for instruments that drop SRQ slowly.
- **`vxi11_host` listens on all interfaces:** on purpose; macOS lets an ordinary user bind port 111 only on
  INADDR_ANY. It is a development server.
