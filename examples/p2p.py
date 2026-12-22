import sys
import time

import datachannel

datachannel.init()

if len(sys.argv) > 1 and sys.argv[1] == 'host':
    p = datachannel.peer()
    p.wait()
    print('send this to the other player:')
    print(datachannel.encode(p.sdp()))
    p.connect(datachannel.decode(input('paste their reply: ')))
else:
    p = datachannel.peer(datachannel.decode(input('paste host code: ')))
    p.wait()
    print('send this back to the host:')
    print(datachannel.encode(p.sdp()))

p.wait()

print(p.state())

frame = 0
while p.state() == 'open':
    p.send(f'frame {frame}'.encode(), channel=1)
    if frame % 60 == 0:
        p.send(f'tick {frame // 60}'.encode())
    while msg := p.recv():
        print('events', msg)
    while msg := p.recv(channel=1):
        if frame % 60 == 0:
            print('frames', msg)
    frame += 1
    time.sleep(1 / 60)
