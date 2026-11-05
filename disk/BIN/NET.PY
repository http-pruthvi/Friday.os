import socket, select, http.client, struct
print("hostname lookup 10.0.2.2:", socket.getaddrinfo("10.0.2.2", 8000, socket.AF_INET, socket.SOCK_STREAM)[0][4])
u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
u.settimeout(3)
u.sendto(b"hello udp", ("10.0.2.2", 9999))
d, a = u.recvfrom(100)
print("udp echo:", d, a)
c = http.client.HTTPConnection("10.0.2.2", 8000, timeout=5)
c.request("GET", "/")
r = c.getresponse()
b = r.read()
print("http", r.status, len(b), "bytes")
c.close()
try:
    ip = socket.gethostbyname("example.com")
    print("dns example.com ->", ip)
except Exception as e:
    print("dns failed", e)
print("NET OK")
