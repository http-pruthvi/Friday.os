#include "kernel.h"
/* Friday AI, offline mode (no key, no network): a small built-in helper that knows Friday OS itself.
 * It is NOT a language model: it matches keywords of the question against a fixed list of answers, does integer arithmetic,
 * opens apps and reads a few live values (IP, uptime). Everything it says is written by hand in this file. */

typedef struct { const char *kw; const char *answer; } kb_t;
/* kw: space separated word starts; a leading '!' marks a keyword that is enough on its own. A question needs 2 matching words otherwise. */
static const kb_t KB[] = {
{ "!madad !help commands command list", "Terminal commands: help, ls, cat FILE, about, mem, time, uptime, ip, ping, dns, wget, diag, ps, disks, open APP, reboot, shutdown. Run a Linux program by its name from /BIN (python3, lua, busybox)." },
{ "kaun apps app programs available", "Apps: Terminal, Files, Notepad, Browser, Paint, Photos, Music, Tasks, Settings, Writer (Word-like), Sheets (Excel-like), Slides (PowerPoint-like), Code, Packages, Breakout, Friday AI and the student apps in the launcher." },
{ "launcher search find app", "Open the launcher from the dock (first icon) and just type the name of an app to search. Arrow keys or the mouse wheel scroll the list." },
{ "!writer word !docx document", "Writer: Ctrl+B/I/U style text, Ctrl+S save, Ctrl+O open, Ctrl+F find, Ctrl+J ask Friday AI. Save As with a name ending .DOCX gives a Word file, File > Export as PDF gives a PDF." },
{ "!sheets !excel !xlsx spreadsheet formula csv", "Sheets: formulas like SUM, AVERAGE, IF, VLOOKUP, SUMIF, COUNTIF; Ctrl+D fills down; Data menu sorts and filters; Chart menu makes column, line and pie charts. Saves .FSH, .XLSX or .CSV by the file name extension." },
{ "!slides !powerpoint !pptx presentation present", "Slides: Ctrl+M new slide, Ctrl+P presents (Right/Space next, Esc exits), Insert menu adds shapes, text boxes, pictures, lines. Save As with .PPTX gives a PowerPoint file." },
{ "code editor !python lua run syntax", "Code editor: syntax colours for C, Python, Lua, JavaScript, asm, JSON. Ctrl+R runs .PY and .LUA files, Ctrl+K comments lines, Ctrl+F finds (type :42 to jump to line 42), Ctrl+J asks Friday AI." },
{ "ask ctrl+j ctrl j edit rewrite improve", "Ctrl+J in Notepad, Writer and Code sends the selected text (or the whole text) to Friday AI and puts the answer in place. Ctrl+Z undoes it. That needs an API key; the offline helper cannot rewrite text." },
{ "key api gemini openai online internet setup", "To get real AI answers: get a free key (aistudio.google.com), then type  /key YOUR_KEY  in the Friday AI window (Ctrl+V pastes). Settings are saved in /AI.CFG. Without a key I answer in offline mode." },
{ "!voice speak !microphone mic bridge", "Voice: run tools/friday_bridge.py on the host PC (needs a microphone and VirtualBox's COM2 mapped to a pipe). Say 'Friday open paint' or ask a question; answers are spoken back. See AI_VOICE.md." },
{ "hang atak !crash !panic !bsod blue red kernel", "A red panic screen means the kernel hit a fatal error. R restarts, S saves CRASH.TXT to the disk, D opens a small debugger (regs, bt, m ADDR). After a restart, Terminal 'crashlog' shows the saved report. Send me that text." },
{ "!debugger !debugger !debug regs backtrace", "On the panic screen press D: commands regs, bt (function names), m 0xADDR [N] (memory dump), log, save, reboot, q. Needs a PS/2 keyboard (USB-only keyboards do not work there yet)." },
{ "atakta !mouse pointer cursor jump virtualbox tablet", "Mouse problems in VirtualBox: set Pointing Device to PS/2 Mouse (or USB Tablet), then run 'mouse' and 'diag' in the Terminal and send the output." },
{ "net network internet ip wifi ethernet adapter dhcp", "Network needs an Intel PRO/1000 adapter (NAT or Bridged) in VirtualBox. Terminal: ip, ping HOST, dns HOST, wget URL. No Wi-Fi driver yet." },
{ "!tala !password lock login forgot", "Settings > Lock Screen sets a password; Ctrl+Shift+L locks. If you forgot it, delete LOCK.CFG from the disk with another OS (there is no other recovery)." },
{ "badlo badal rang !dark mode theme color accent !wallpaper appearance", "Settings > Appearance: Light/Dark/Auto, accent colours, presets, fonts. Settings > Wallpaper: scenes, your own picture from /PICS, slideshow." },
{ "!band !shutdown poweroff restart !reboot turn off", "Power menu (top-right icon) or Terminal: shutdown, reboot. Settings > Power has the same buttons." },
{ "install package packages !fpkg download program", "Packages app, or Terminal: fpkg get URL [NAME], fpkg list, fpkg rm NAME. Programs go to /BIN and run by name." },
{ "!python lua busybox script linux elf", "Linux programs run from /BIN: python3 /FILE.PY, lua /FILE.LUA, busybox applets. Static and dynamic x86-64 ELF files work; GUI toolkits like GTK/Qt do not." },
{ "disk usb second mount drive", "Terminal: disks lists drives; dls N, dcat N /FILE, dcp N /FILE NAME read a second FAT32 disk (read-only). The USB stick you boot from is used for the system files." },
{ "terminal tab split shortcut ctrl", "Terminal: Ctrl+Shift+T new tab, W close, D split/merge, N next. Ctrl+C stops a program, Ctrl+Z pauses it, NAME & runs in the background (jobs, fg, bg, kill %N)." },
{ "!diag report bug problem issue", "When something breaks, run 'diag' in the Terminal and send me the whole output (build id, mouse, USB, network, AI status). For a crash also send 'crashlog'." },
{ "real pc boot usb stick hardware", "Booting on a real PC: UEFI only, write the image to a USB stick, turn off Secure Boot. Keyboard and mouse work over PS/2 or USB (xHCI). Untested on real hardware so far; see BOOT_ON_REAL_PC.md." },
{ "who what friday os about made", "Friday OS is a 64-bit, mouse-first hobby operating system (x86-64, UEFI via Limine, written in C and NASM) by Pruthvi, with its own desktop, Office apps, TLS networking, Linux program support and this assistant." },
{ "who you are your name assistant", "I am Friday AI. Offline I am a small built-in helper that knows Friday OS. With an API key I forward your questions to a real language model." },
{ "dheema speed slow lag performance fast", "Slow in a VM? Settings > Appearance: set glass blur Off and reduce transparency; give the VM 2+ CPUs and enable hardware virtualization. Run 'idle' to see CPU idle percent." },
{ "file files folder copy delete save", "Files app: double-click opens a file in the right app, typing searches all sub-folders. System files are protected; Terminal 'sysprot off' lifts that until reboot." },
};

static const struct { const char *kw; const char *name; } APPS[] = {
{ "terminal", "terminal" }, { "files", "files" }, { "notepad", "notepad" }, { "browser", "browser" }, { "paint", "paint" }, { "photos", "photos" },
{ "music", "music" }, { "settings", "settings" }, { "tasks", "tasks" }, { "writer", "writer" }, { "word", "writer" }, { "sheets", "sheets" }, { "excel", "sheets" },
{ "!slides", "slides" }, { "powerpoint", "slides" }, { "code", "code" }, { "packages", "packages" }, { "breakout", "breakout" },
};

static char lw[400];                                  /* lowercased question */
static bool has_word(const char *w, int len) {        /* is there a word in lw that starts with w[0..len) ? */
    for (const char *p = lw; *p;) {
        while (*p == ' ') p++;
        const char *s = p; while (*p && *p != ' ') p++;
        if (p - s >= len && !kstrncmp(s, w, (size_t)len)) return true;
    }
    return false;
}

/* integer arithmetic: + - * / % ( ) with the usual precedence */
static const char *ep; static bool eerr;
static int64_t e_expr(void);
static int64_t e_atom(void) {
    while (*ep == ' ') ep++;
    if (*ep == '(') { ep++; int64_t v = e_expr(); while (*ep == ' ') ep++; if (*ep == ')') ep++; else eerr = true; return v; }
    if (*ep == '-') { ep++; return -e_atom(); }
    if (*ep < '0' || *ep > '9') { eerr = true; return 0; }
    int64_t v = 0; while (*ep >= '0' && *ep <= '9') { v = v * 10 + (*ep - '0'); ep++; if (v > 4000000000000000LL) { eerr = true; return 0; } }
    return v;
}
static int64_t e_term(void) {
    int64_t v = e_atom();
    for (;;) {
        while (*ep == ' ') ep++;
        char c = *ep;
        if (c == '*' || c == 'x') { ep++; int64_t r = e_atom(); v *= r; }
        else if (c == '/' || c == '%') { ep++; int64_t r = e_atom(); if (!r) { eerr = true; return 0; } v = c == '/' ? v / r : v % r; }
        else return v;
        if (v > 4000000000000000LL || v < -4000000000000000LL) { eerr = true; return 0; }
    }
}
static int64_t e_expr(void) {
    int64_t v = e_term();
    for (;;) { while (*ep == ' ') ep++; if (*ep == '+') { ep++; v += e_term(); } else if (*ep == '-') { ep++; v -= e_term(); } else return v; }
}
static bool mchar(const char *q, int i) {
    char c = q[i];
    if ((c >= '0' && c <= '9') || c == ' ' || c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '(' || c == ')') return true;
    if (c != 'x') return false;                                            /* "6 x 7": an x between two numbers */
    int l = i - 1; while (l >= 0 && q[l] == ' ') l--;
    int r = i + 1; while (q[r] == ' ') r++;
    return l >= 0 && q[l] >= '0' && q[l] <= '9' && q[r] >= '0' && q[r] <= '9';
}
static bool try_math(const char *q, char *out, int max) {
    int a = -1, b = -1; bool op = false;                                   /* the longest stretch made only of digits, spaces and + - * / x % ( ) */
    for (int i = 0; q[i];) {
        int s = i; bool o = false, dg = false;
        while (q[i] && mchar(q, i)) {
            if (q[i] >= '0' && q[i] <= '9') dg = true; else if (q[i] != ' ') o = true;
            i++;
        }
        if (i == s) { i++; continue; }
        if (dg && o && i - s > b - a) { a = s; b = i; op = true; }
    }
    if (!op) return false;
    char ex[120]; int n = 0; for (int i = a; i < b && n < (int)sizeof ex - 1; i++) ex[n++] = q[i]; ex[n] = 0;
    ep = ex; eerr = false; int64_t v = e_expr(); while (*ep == ' ') ep++;
    if (eerr || *ep) return false;
    ksnprintf(out, (size_t)max, "%s = %ld", ex, (long)v);
    return true;
}

bool ai_local(const char *q, char *out, int max) {
    int n = 0; for (; q[n] && n < (int)sizeof lw - 1; n++) { char c = q[n]; lw[n] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : (c == ',' || c == '?' || c == '!' || c == ';') ? ' ' : c; } lw[n] = 0;
    if (!kstrncmp(q, "The user is in a", 16)) { kstrcpy_n(out, "[offline] I cannot rewrite or answer from text here. Add an API key (/key YOUR_KEY in the Friday AI window) for this.", (size_t)max); return false; }
    char math[160];
    if (try_math(lw, math, sizeof math)) { ksnprintf(out, (size_t)max, "[offline] %s", math); return true; }
    bool wants_open = has_word("open", 4) || has_word("kholo", 5) || has_word("khol", 4) || has_word("launch", 6) || has_word("start", 5) || has_word("chalu", 5);
    if (wants_open) for (unsigned i = 0; i < sizeof APPS / sizeof APPS[0]; i++)
        if (has_word(APPS[i].kw, (int)kstrlen(APPS[i].kw))) { ksnprintf(out, (size_t)max, "[offline] Opening %s.\nACTION: open %s", APPS[i].name, APPS[i].name); return true; }
    if (has_word("uptime", 6) || (has_word("how", 3) && has_word("long", 4) && has_word("running", 7))) { unsigned long s = (unsigned long)(ticks / 100); ksnprintf(out, (size_t)max, "[offline] Up for %lu min %lu s.", s / 60, s % 60); return true; }
    if ((has_word("my", 2) || has_word("what", 4) || has_word("show", 4)) && has_word("ip", 2) && !has_word("ipad", 4)) {
        if (!net.bound) { kstrcpy_n(out, "[offline] No IP yet (DHCP not finished or no network card).", (size_t)max); return true; }
        char s[16]; net_ip_str(net.ip, s); ksnprintf(out, (size_t)max, "[offline] My IP is %s.", s); return true;
    }
    if (has_word("hi", 2) || has_word("hello", 5) || has_word("hey", 3) || has_word("namaste", 7) || has_word("namaskar", 8)) if (kstrlen(q) < 25) { kstrcpy_n(out, "[offline] Hi! Ask me about Friday OS (commands, apps, shortcuts, crashes), give me a sum like 12*7, or say 'open paint'. Hinglish is fine.", (size_t)max); return true; }
    if (has_word("thank", 5) || has_word("shukriya", 8) || has_word("dhanyavad", 9)) { kstrcpy_n(out, "[offline] You are welcome!", (size_t)max); return true; }
    int best = -1, bscore = 0;
    for (unsigned i = 0; i < sizeof KB / sizeof KB[0]; i++) {
        int score = 0; bool strong = false;
        for (const char *p = KB[i].kw; *p;) {
            while (*p == ' ') p++;
            bool st = *p == '!'; if (st) p++;
            const char *s = p; while (*p && *p != ' ') p++;
            if (p > s && has_word(s, (int)(p - s))) { score++; if (st) strong = true; }
        }
        if (strong) score += 2;
        if (score > bscore) { bscore = score; best = (int)i; }
    }
    if (best >= 0 && bscore >= 2) { ksnprintf(out, (size_t)max, "[offline] %s", KB[best].answer); return true; }
    kstrcpy_n(out, "[offline] I only know Friday OS (commands, apps, shortcuts, crashes, network). Try: 'what commands are there', 'how do I open paint', '12*7'. For anything else add an API key: /key YOUR_KEY.", (size_t)max);
    return true;
}
