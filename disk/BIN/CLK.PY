import time
t = time.monotonic()
s = {time.monotonic_ns() for _ in range(3000)}
print("distinct", len(s) > 50, "mono", time.monotonic() - t < 5)
