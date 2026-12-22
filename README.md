# datachannel

Peer-to-peer sockets for Python games. Two players connect directly by swapping one short code each over any chat app. No server to host, networking runs on C threads, your render loop just polls.

```
pip install datachannel
```

Built on [libdatachannel](https://github.com/paullouisageneau/libdatachannel) (WebRTC data channels).

## Quick start

```python
import datachannel

datachannel.init()
p = datachannel.peer()
p.wait()

print(datachannel.encode(p.sdp()))  # send this to your friend
p.connect(datachannel.decode(input('their code: ')))
p.wait()
```

Your friend:

```python
p = datachannel.peer(datachannel.decode(input('host code: ')))
p.wait()

print(datachannel.encode(p.sdp()))  # send this back
p.wait()
```

`wait()` blocks until the next step is ready: until `sdp()` is read it waits for the code, after that for the connection. In a game skip it and poll `p.sdp()` and `p.state()` from the render loop instead.

## Game loop

```python
while p.state() == 'open':
    p.send(pack_input(), channel=1)

    while msg := p.recv(channel=1):
        apply_remote_input(msg)

    while msg := p.recv():
        handle_event(msg)

    update()
    render()
```

Every call in the loop returns immediately. Networking runs on C threads inside libdatachannel; Python only polls.

## Channels

Each peer has three channels over the same connection, picked with `channel=`.

| | `0` (default) | `1` | `2` |
|---|---|---|---|
| delivery | guaranteed | best effort | guaranteed |
| order | ordered | unordered | ordered |
| retransmits | until delivered | none | until delivered |
| like | TCP | UDP | TCP |
| use for | events, chat, game start/end | input, positions, per-frame state | bulk data: levels, replays, saves |

Channels are independent: a large transfer on `2` never delays events on `0`.
Messages keep their boundaries: one `send` is one `recv`. Max message size is 256 KiB, `send` raises `ValueError` above that. Send big data in chunks. Keep channel `1` messages under ~1200 bytes so they fit a single packet.

## API

| | |
|---|---|
| `datachannel.init(stun=...)` | start libdatachannel, call once at startup, import itself runs nothing. `stun` defaults to `stun:stun.l.google.com:19302`, used by every `peer()` after |
| `datachannel.peer()` | create the host side |
| `datachannel.peer(sdp)` | create the guest side from the host's description |
| `p.wait()` | before `sdp()` was read: block until it is ready, after: block until open or closed |
| `p.sdp()` | local description as `bytes`, `None` until ready |
| `p.connect(sdp)` | host only: apply the guest's description |
| `p.state()` | `'connecting'`, `'open'` or `'closed'` |
| `p.send(data, channel=0)` | send `bytes`, `bytearray`, `memoryview` or numpy array, raises `ConnectionError` if not open |
| `p.recv(channel=0)` | next message as `bytes`, `None` if empty |
| `p.buffered(channel=0)` | bytes queued but not yet sent |
| `p.close()` | close the connection, also done on garbage collection |
| `datachannel.encode(sdp)` | description to short code |
| `datachannel.decode(code)` | short code to description |
| `datachannel.logger(level)` | enable libdatachannel logging, `1` (fatal) to `6` (verbose) |

## Threads and interpreters

- Supports free-threaded Python (no GIL) and subinterpreters with their own GIL.
- libdatachannel callbacks never touch Python, they only set flags. All Python calls happen on your threads.
- Intended use is one owner per peer, typically the main loop. Calls from other threads are safe, not coordinated.

## How it works

```
1. host creates a peer, learns its address     (public IPv4 via STUN)
2. host sends a code over chat                 (Discord, Steam, SMS, anything)
3. guest replies with its code
4. both punch a hole through their routers     (UDP hole punching)
5. direct encrypted connection                 (DTLS + SCTP)
```

- **Signaling** is the code exchange. The chat app is the only third party and it only sees the codes.
- **STUN** server (Google by default, set with `init(stun=...)`) tells each peer its public address. No game traffic goes through it. Peers do not need the same one.
- **Encryption** is always on (DTLS). The code carries a certificate fingerprint so nobody can impersonate either side.
- **Codes** pack only what is needed: ICE credentials, fingerprint, public IPv4 and port. One base64 string of about 90 characters. It contains your public IP address, share it privately.

## Limits

- **Some networks block hole punching** (symmetric NAT, some mobile carriers and corporate networks). There is no relay (TURN), so these players cannot connect. Most home networks work.
- **Internet only.** Codes hold the public IPv4 address, no LAN and no IPv6. Two players behind the same router may not connect. `encode` raises `ValueError` when there is no public address.
- **The guest waits about 2.5 minutes** for the host to paste the reply, then its peer is `closed` and both start over.
- **Codes are single use.** Every new connection needs a new exchange.
- **Two peers per connection.** For more players create one peer per pair.
- **Browsers need the same codec.** Copy `encode` and `decode` from `examples/web.html`.

## Examples

- `examples/p2p.py`: two players over the internet, run `python p2p.py host` on one machine and `python p2p.py` on the other
- `examples/web.html`: browser guest for `python p2p.py host`

## Building from source

Dependencies come from [vcpkg](https://vcpkg.io).

```
vcpkg install
pip install .
```

On Windows:

```
vcpkg install --triplet x64-windows-static-md --host-triplet x64-windows-static-md
pip install .
```

## License

MIT. Wheels bundle libdatachannel (MPL-2.0) and its dependencies, see [licenses](https://github.com/szabolcsdombi/datachannel/tree/main/licenses).
