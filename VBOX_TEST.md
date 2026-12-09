# VirtualBox test checklist (10 minutes) - what is still unverified

Everything below was only tested in QEMU. Please run it once in VirtualBox and send back the `diag` text (or a screenshot) plus what went wrong.

## VM settings
- System: EFI enabled, 1 GB+ RAM. Display: 1280x800 or any, VMSVGA/VBoxSVGA.
- Storage: friday.vdi on SATA. Network: Intel PRO/1000 MT Desktop, NAT.
- Audio (optional): Intel HD Audio or ICH AC97.
- USB: enable the xHCI (USB 3.0) controller. System > Pointing Device: **USB Tablet** (run 1), then **PS/2 Mouse** (run 2).
- For voice only: Serial Ports > Port 2: enabled, Host Pipe, `\\.\pipe\os_friday`, "Create Pipe".

## 1. Boot + mouse (the open bug: pointer teleports / does not follow)
1. Boot. Open Terminal (icon in the dock), type `diag`, press Enter.
2. Move the mouse around for 20 seconds, click a few windows, type `diag` again.
3. Send both `diag` outputs. The line "PS/2 packets ... bad first byte ... timeouts ... jumps filtered ..." and "USB reports ..." show whether packets are lost.
4. Say which Pointing Device you used and whether the pointer followed the real mouse.

## 2. Friday AI (needs internet in the VM)
1. Get a free key at aistudio.google.com (or any OpenAI-compatible service).
2. Open "Friday AI" (purple chat icon). Type `/key ` then paste the key with Ctrl+V, Enter.
3. Ask: `what is a kernel panic`. Expected: an answer in a few seconds.
4. If you see an error, send the exact text (e.g. "HTTP 404", "secure connection failed ... - <reason>"). If the model name is rejected: `/model NAME` with a model your service has.
5. Notepad: type a sentence, Ctrl+A, Ctrl+J. Code editor: same with a `// comment`.
6. Terminal: `ai hello` should answer too.

## 3. Voice (optional, needs the host script)
1. `pip install SpeechRecognition pyaudio pyttsx3` on the Windows PC.
2. With the VM running: `python friday_bridge.py --pipe \\.\pipe\os_friday` (type a phrase) and then with `--voice` (speak).
3. Try: "open files", "open code", "what is Friday OS". Send what the script prints.

## What to send back
`diag` output (before and after moving the mouse), the exact error texts, VirtualBox version, and which of the three parts worked.
