#!/usr/bin/env python3
"""Friday host bridge: speech/text -> intent -> 4-byte packet -> Friday OS over COM2.

VirtualBox: set COM2 to 'Host Pipe', path \\\\.\\pipe\\os_friday (Windows) and tick 'Create Pipe',
            or a unix socket path on Linux/macOS.
  python friday_bridge.py --pipe \\\\.\\pipe\\os_friday          # type commands
  python friday_bridge.py --unix /tmp/friday.sock --voice        # microphone (needs SpeechRecognition)
Packet: AA 55 CMD ARG [text].  CMD 1 launch(app) 2 close 3 launcher 4 text 5 ping 6 minimize
        7 reboot(A5) 8 shutdown(A5) 9 play track 10 pause/resume 11 volume.  The kernel answers 0x06 for every accepted packet.
"""
import argparse, re, socket, sys, time

APPS = {"terminal": 0, "paint": 1, "about": 2, "tasks": 3, "files": 4, "notepad": 5, "breakout": 6, "settings": 7, "photos": 8, "music": 9, "browser": 10}
# keyword -> app (English / Hinglish / Marathi); first match wins, no LLM needed (<1 ms)
KEYS = [
    (r"terminal|command|cmd|टर्मिनल|कमांड", "terminal"),
    (r"paint|draw|drawing|पेंट|चित्र", "paint"),
    (r"about|info|माहिती", "about"),
    (r"task|process|manager|टास्क", "tasks"),
    (r"files?|folder|explorer|फाईल|फाइल|फोल्डर", "files"),
    (r"notepad|note|text editor|नोटपॅड|नोट", "notepad"),
    (r"breakout|game|khel|खेळ|गेम", "breakout"),
    (r"settings?|setting|सेटिंग", "settings"),
    (r"browser|web|internet|chrome|ब्राउझर|इंटरनेट", "browser"),
    (r"music|song|songs|player|gaana|gane|संगीत|गाणी|गाणे", "music"),
    (r"photos?|pictures?|images?|gallery|फोटो|चित्रे", "photos"),
]
OPEN = r"open|launch|start|run|show|kholo|khol|चालू|उघड|सुरू|ओपन"

def intent(text):
    t = text.lower().strip()
    m = re.search(r"volume (\d+)", t)
    if m: return (11, min(100, int(m.group(1))))
    if re.search(r"pause|stop music|resume|थांब", t): return (10, 0)
    if re.search(r"ode|joy", t): return (9, 0)
    if re.search(r"elise", t): return (9, 1)
    if re.search(r"mouse run|chiptune|play (a )?song|gaana laga|गाणे लाव", t): return (9, 2)
    if re.search(r"close|band|बंद", t) and not re.search(OPEN, t):  return (2, 0)
    if re.search(r"minimi[sz]e|hide|लपव", t):                      return (6, 0)
    if re.search(r"launcher|all apps|start menu|menu|सर्व", t):     return (3, 0)
    if re.search(r"shut ?down|power off|बंद कर.*संगणक", t) and "confirm" in t: return (8, 0xA5)
    if re.search(r"restart|reboot", t) and "confirm" in t:          return (7, 0xA5)
    for pat, app in KEYS:
        if re.search(pat, t): return (1, APPS[app])
    return None

def packet(cmd, arg, text=b""):
    return bytes([0xAA, 0x55, cmd, arg]) + text

class Link:
    def __init__(self, a):
        if a.unix:
            self.s = socket.socket(socket.AF_UNIX); self.s.connect(a.unix); self.f = None
        elif a.tcp:
            h, p = a.tcp.split(":"); self.s = socket.create_connection((h, int(p))); self.f = None
        else:
            self.f = open(a.pipe, "r+b", buffering=0); self.s = None
    def send(self, b):
        (self.s.sendall(b) if self.s else self.f.write(b))
    def ack(self, timeout=0.5):
        if not self.s: return None
        self.s.settimeout(timeout)
        try: return self.s.recv(1)
        except socket.timeout: return None

def handle(link, text):
    t0 = time.perf_counter()
    text = text.strip()
    if not text: return
    b = text.encode("ascii", "replace")[:47]
    link.send(packet(4, len(b), b))                      # show what we heard
    a1 = link.ack()
    it = intent(text)
    a2 = None
    if it:
        link.send(packet(*it)); a2 = link.ack()          # wait for each ack: never close with bytes in flight
    print(f"{text!r} -> {it}  ack={a1!r},{a2!r}  {(time.perf_counter()-t0)*1000:.1f} ms")

def main():
    ap = argparse.ArgumentParser()
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--pipe"); g.add_argument("--unix"); g.add_argument("--tcp")
    ap.add_argument("--voice", action="store_true", help="use the microphone (pip install SpeechRecognition pyaudio)")
    ap.add_argument("--say", help="send one phrase and exit")
    a = ap.parse_args()
    link = Link(a)
    if a.say: handle(link, a.say); return
    if a.voice:
        import speech_recognition as sr
        r = sr.Recognizer(); mic = sr.Microphone()
        with mic: r.adjust_for_ambient_noise(mic)
        print("Friday is listening...")
        while True:
            with mic: audio = r.listen(mic)
            try: handle(link, r.recognize_google(audio, language="en-IN"))
            except Exception as e: print("?", e)
    else:
        print("Type a command (e.g. 'open files', 'close', 'launcher'):")
        for line in sys.stdin: handle(link, line)

if __name__ == "__main__":
    main()
