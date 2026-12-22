import base64
import io
import ipaddress
import re

CANDIDATES = ['host', 'srflx', 'relay']
PRIORITY = {'host': 126, 'srflx': 100, 'relay': 0}

SDP = '''v=0
o=rtc 0 0 IN IP4 127.0.0.1
s=-
t=0 0
a=group:BUNDLE 0
a=fingerprint:sha-256 {fingerprint}
m=application 9 UDP/DTLS/SCTP webrtc-datachannel
c=IN IP4 0.0.0.0
a=mid:0
a=sctp-port:5000
a=max-message-size:262144
a=setup:{setup}
a=ice-ufrag:{ufrag}
a=ice-pwd:{pwd}
{candidates}a=end-of-candidates
'''


def encode(sdp):
    text = sdp.decode()
    ufrag = re.search(r'a=ice-ufrag:(\S+)', text)[1]
    pwd = re.search(r'a=ice-pwd:(\S+)', text)[1]
    fingerprint = re.search(r'a=fingerprint:sha-256 (\S+)', text)[1]

    candidates = re.findall(r'a=candidate:\S+ 1 UDP \d+ ([\d.]+) (\d+) typ (\w+)', text)
    candidates = [x for x in candidates if ipaddress.IPv4Address(x[0]).is_global]
    if not candidates:
        raise ValueError('no public ipv4 address')

    data = f'{ufrag}-{pwd}-'.encode()
    data += bytes(['a=setup:active' in text])
    data += bytes.fromhex(fingerprint.replace(':', ''))
    for ip, port, typ in candidates:
        data += bytes([CANDIDATES.index(typ)]) + ipaddress.IPv4Address(ip).packed + int(port).to_bytes(2, 'big')

    return base64.b64encode(data).decode()


def decode(code):
    ufrag, pwd, data = base64.b64decode(code).split(b'-', 2)
    data = io.BytesIO(data)
    setup = 'active' if data.read(1) == b'\1' else 'actpass'
    fingerprint = data.read(32).hex(':').upper()

    candidates = ''
    while kind := data.read(1):
        typ = CANDIDATES[kind[0]]
        ip = ipaddress.IPv4Address(data.read(4))
        port = int.from_bytes(data.read(2), 'big')
        n = candidates.count('\n') + 1
        priority = PRIORITY[typ] << 24 | (65535 - n) << 8 | 255
        candidates += f'a=candidate:{n} 1 UDP {priority} {ip} {port} typ {typ}\n'

    sdp = SDP.format(fingerprint=fingerprint, setup=setup, ufrag=ufrag.decode(), pwd=pwd.decode(), candidates=candidates)
    return sdp.replace('\n', '\r\n').encode()
