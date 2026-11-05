import sys, math, json, re, collections, itertools, hashlib, time
print("Python", sys.version.split()[0], "on Friday OS", sys.platform)
print("sqrt(2) =", round(math.sqrt(2), 6), "| pi =", round(math.pi, 5))
d = {"os": "Friday", "ok": True, "n": [1, 2, 3]}
print(json.dumps(d, sort_keys=True))
print(re.findall(r"\d+", "a1 b22 c333"))
print(collections.Counter("mississippi").most_common(2))
print(sum(i * i for i in range(1000)))
print(hashlib.sha256(b"friday").hexdigest()[:16])
