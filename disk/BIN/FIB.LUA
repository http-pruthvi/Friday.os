local function fib(n) if n < 2 then return n end return fib(n-1) + fib(n-2) end
print("Lua " .. _VERSION .. " on Friday OS")
print("fib(24) = " .. fib(24))
local t = {}
for i = 1, 10 do t[#t+1] = (i * 7919) % 31 end
table.sort(t)
print("sorted: " .. table.concat(t, " "))
print(string.format("%5.2f %s %d", math.pi, string.rep("ab", 3), os.time() > 0 and 1 or 0))
