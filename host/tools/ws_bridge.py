#!/usr/bin/env python3
"""WebSocket <-> TCP bridge for the MeshSyd web app (host/web): browsers can't open raw TCP.

  ws_bridge.py [--listen 8765] [--target 127.0.0.1:5000]
  then open the page with ?ws=localhost:8765

Bytes pass through unchanged (the serial companion framing), so the target can be tools/fake_node.py --tcp
or a Wi-Fi companion node. Needs: pip install websockets
"""
import asyncio, sys
import websockets

def arg(name, default):
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else default

LISTEN = int(arg("--listen", "8765"))
HOST, PORT = arg("--target", "127.0.0.1:5000").rsplit(":", 1)

async def session(ws):
    r, w = await asyncio.open_connection(HOST, int(PORT))
    print("bridge: open", flush=True)
    async def up():
        async for m in ws:
            w.write(m if isinstance(m, bytes) else m.encode()); await w.drain()
    async def down():
        while d := await r.read(4096):
            await ws.send(d)
    done, pending = await asyncio.wait([asyncio.create_task(up()), asyncio.create_task(down())],
                                       return_when=asyncio.FIRST_COMPLETED)
    for t in pending: t.cancel()
    w.close()
    print("bridge: closed", flush=True)

async def main():
    async with websockets.serve(session, "127.0.0.1", LISTEN):
        print(f"bridge: ws://127.0.0.1:{LISTEN} -> {HOST}:{PORT}", flush=True)
        await asyncio.Future()

asyncio.run(main())
