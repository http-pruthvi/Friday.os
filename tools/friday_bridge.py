#!/usr/bin/env python3
"""Friday host bridge: speech/text -> intent -> 4-byte packet -> Friday OS over COM2.

VirtualBox: set COM2 to 'Host Pipe', path \\\\.\\pipe\\os_friday (Windows) and tick 'Create Pipe',
            or a unix socket path on Linux/macOS.
  python friday_bridge.py --pipe \\\\.\\pipe\\os_friday          # type commands
  python friday_bridge.py --unix /tmp/friday.sock --voice        # microphone (needs SpeechRecognition; pyttsx3 makes Friday talk back)
Anything that is not a short app command ("open files", "close", "volume 40") is sent as a question (CMD 12) to Friday AI inside the OS.
The OS sends its spoken answer back as 0x02 <text> 0x03, which this bridge reads aloud (pyttsx3) or prints.
Packet: AA 55 CMD ARG [text].  CMD 1 launch(app) 2 close 3 launcher 4 text 5 ping 6 minimize
        7 reboot(A5) 8 shutdown(A5) 9 play track 10 pause/resume 11 volume 12 ask AI (ARG = length <= 250, then text).  The kernel answers 0x06 for every accepted packet.
"""
import argparse, os, queue, re, socket, sys, threading, time

APPS = {"terminal": 0, "paint": 1, "about": 2, "tasks": 3, "files": 4, "notepad": 5, "breakout": 6, "settings": 7, "photos": 8, "music": 9, "browser": 10,
        "writer": 12, "sheets": 13, "slides": 14, "code": 15, "ai": 17}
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
    (r"\b(ai|assistant|chatbot|chat)\b|एआय", "ai"),
    (r"writer|word processor|document|डॉक्युमेंट", "writer"),
    (r"sheets?|excel|spreadsheet", "sheets"),
    (r"slides?|powerpoint|presentation", "slides"),
    (r"\bcode\b|code editor|vs ?code", "code"),
    (r"photos?|pictures?|images?|gallery|फोटो|चित्रे", "photos"),
]
OPEN = r"open|launch|start|run|show|kholo|khol|चालू|उघड|सुरू|ओपन"

def intent(text):
    t = text.lower().strip()
    m = re.search(r"volume (\d+)", t)
    if m: return (11, min(100, int(m.group(1))))
    if re.search(r"pause|stop music|resume|थांब", t): return (10, 0)
    if re.search(r"\bode\b|\bjoy\b", t): return (9, 0)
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
    """packets out; a reader thread sorts the bytes coming back: 0x06 = ack, 0x02 text 0x03 = something Friday wants to say"""
    def __init__(self, a):
        if a.unix:
            self.s = socket.socket(socket.AF_UNIX); self.s.connect(a.unix); self.f = None
        elif a.tcp:
            h, p = a.tcp.split(":"); self.s = socket.create_connection((h, int(p))); self.f = None
        else:
            self.f = open(a.pipe, "r+b", buffering=0); self.s = None
        self.acks = queue.Queue(); self.said = queue.Queue(); self.tts = None
        try:
            import pyttsx3; self.tts = pyttsx3.init()
        except Exception: pass
        threading.Thread(target=self._reader, daemon=True).start()
    def _read1(self):
        if self.s: return self.s.recv(1)
        if os.name == "nt":                                  # a blocking read on a Windows pipe handle would block our writes too: only read what is already there
            import ctypes, msvcrt
            h = msvcrt.get_osfhandle(self.f.fileno()); avail = ctypes.c_ulong(0)
            while True:
                if not ctypes.windll.kernel32.PeekNamedPipe(h, None, 0, None, ctypes.byref(avail), None): return b""
                if avail.value: return self.f.read(1)
                time.sleep(0.01)
        return self.f.read(1)
    def _reader(self):
        buf = None
        while True:
            try: c = self._read1()
            except Exception: return
            if not c: return
            c = c[0]
            if buf is None:
                if c == 6: self.acks.put(1)
                elif c == 2: buf = bytearray()
            elif c == 3:
                text = buf.decode("ascii", "replace"); buf = None
                self.speak(text); self.said.put(text)       # speak first: --say exits as soon as the text is queued
            else: buf.append(c)
    def speak(self, text):
        print("Friday:", text, flush=True)
        if self.tts:
            try: self.tts.say(text); self.tts.runAndWait()
            except Exception: pass
    def send(self, b):
        if self.s: self.s.sendall(b)
        else: self.f.write(b)
    def ack(self, timeout=0.5):
        try: return self.acks.get(timeout=timeout) and b"\x06"
        except queue.Empty: return None

WAKE = r"^\s*(hey |ok |okay )?friday[ ,.:]*"
POLITE = r"^(please |can you |could you |zara |jara )?"
def decide(text):
    """('cmd', (cmd, arg)) for short app commands, else ('ask', text) for Friday AI"""
    t = re.sub(WAKE, "", text, flags=re.I).strip()
    it = intent(t)
    starts_open = re.match(POLITE + "(" + OPEN + r")\b", t.lower())
    if it and (len(t.split()) <= 4 or starts_open): return "cmd", it, t
    return "ask", None, t

def handle(link, text):
    t0 = time.perf_counter()
    text = text.strip()
    if not text: return
    kind, it, t = decide(text)
    if kind == "cmd":
        b = t.encode("ascii", "replace")[:47]
        link.send(packet(4, len(b), b))                  # show what we heard
        a1 = link.ack()
        link.send(packet(*it)); a2 = link.ack()          # wait for each ack: never close with bytes in flight
        print(f"{text!r} -> command {it}  ack={a1!r},{a2!r}  {(time.perf_counter()-t0)*1000:.1f} ms")
    elif t:
        b = t.encode("ascii", "replace")[:250]
        link.send(packet(12, len(b), b)); a1 = link.ack()
        print(f"{text!r} -> asked Friday AI  ack={a1!r}")

def main():
    ap = argparse.ArgumentParser()
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--pipe"); g.add_argument("--unix"); g.add_argument("--tcp")
    ap.add_argument("--voice", action="store_true", help="use the microphone (pip install SpeechRecognition pyaudio)")
    ap.add_argument("--say", help="send one phrase and exit")
    ap.add_argument("--wait", type=float, default=0, help="with --say: seconds to wait for the spoken answer")
    a = ap.parse_args()
    link = Link(a)
    if a.say:
        handle(link, a.say)
        try: link.said.get(timeout=a.wait)                # keep the connection open until the spoken answer arrives
        except queue.Empty: pass
        return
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
