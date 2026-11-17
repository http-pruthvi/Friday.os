import asyncio, os, stat
async def serve(r, w):
    line = await r.readline()
    w.write(b"echo " + line); await w.drain(); w.close()
async def main():
    srv = await asyncio.start_unix_server(serve, path="/PYU.SOCK")
    print("socket file:", stat.S_ISSOCK(os.stat("/PYU.SOCK").st_mode))
    r, w = await asyncio.open_unix_connection("/PYU.SOCK")
    w.write(b"unix socket\n"); await w.drain()
    print("asyncio unix:", (await r.readline()).decode().strip())
    w.close(); srv.close()
asyncio.run(main())
