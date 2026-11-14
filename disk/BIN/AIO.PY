import asyncio, socket
async def main():
    a, b = socket.socketpair()
    r, w = await asyncio.open_connection(sock=a)
    r2, w2 = await asyncio.open_connection(sock=b)
    w.write(b"41\n"); await w.drain()
    n = int(await r2.readline())
    w2.write(str(n + 1).encode() + b"\n"); await w2.drain()
    print("asyncio ok:", int(await r.readline()))
asyncio.run(main())
