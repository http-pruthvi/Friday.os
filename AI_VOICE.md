# Friday AI and voice control (added 2026-12-04 .. 2026-12-09)

Short version: Friday OS can talk to an AI service over HTTPS (its own TLS stack, certificates checked), has a chat app, can be asked about its own files and crashes, lets Notepad and Code ask the AI about selected text, and can be controlled by voice through a script on the host PC.

## What exists
| Piece | Where | What it does |
|---|---|---|
| HTTPS POST | src/net.c `http_post_json` | one JSON request/response; POST never reuses a kept-alive connection (a retry can never send it twice) |
| AI client | src/ai.c `ai_query` | builds an OpenAI-style chat request, last 8 messages as history, decodes the answer (JSON escapes, UTF-8 -> ASCII) |
| Chat app "Friday AI" | src/ai.c `app_ai` | window with scroll, word wrap, worker thread (desktop never freezes), commands below |
| Terminal | src/apps.c | `ai <question>`, `open ai` |
| Files for the AI | ai.c | `/crash` (explains CRASH.TXT), `/file NAME [question]` |
| Editors | ai.c `ai_edit_ask/poll` | Ctrl+J in Notepad and Code: selection (or whole text, 2.5 KB) goes out, answer replaces it, Ctrl+Z undoes |
| App actions | ai.c `got_reply` | if the answer ends with `ACTION: open <app>`, that app opens (opening only, never commands) |
| Voice | src/friday.c + tools/friday_bridge.py | host mic -> text -> COM2 -> OS; answers come back as text and are spoken on the host |

## Chat commands
`/key KEY` save the API key, `/model NAME`, `/extra "field":"value"` (extra raw JSON fields, `/extra off`), `/config`, `/clear`, `/file NAME [question]`, `/crash`, `/help`. Ctrl+V pastes (first line of the clipboard).

## Settings: /AI.CFG on the disk
```
host=generativelanguage.googleapis.com
path=/v1beta/openai/chat/completions
model=gemini-2.5-flash
key=...            (typed with /key, never in the image or the git repo)
extra="reasoning_effort":"none"     (optional)
port=443
tls=1
```
Any OpenAI-compatible service works by changing host/path/model/key. The defaults were written from memory and are NOT verified against the real service.

## Voice protocol (COM2, 115200 8N1)
Host -> OS: `0xAA 0x55 CMD ARG [text]`. CMD 1 launch app, 2 close, 3 launcher, 4 show text, 6 minimise, 7/8 reboot/shutdown (ARG 0xA5), 9 play, 10 pause, 11 volume, **12 ask AI (ARG = length <= 250, then the text)**. The OS answers each packet with `0x06`.
OS -> host: `0x02 <ascii text> 0x03` = something to speak (the AI answer to a spoken question).
Routing in the bridge: a short phrase or one that starts with an open-verb is an app command ("open files", "hey Friday open the browser", "volume 40", "close"); everything else is a question for the AI.

## How to run voice
1. VirtualBox: VM Settings > Serial Ports > Port 2: enable, Host Pipe, path `\\.\pipe\os_friday`, tick "Create Pipe".
2. Host PC: `pip install SpeechRecognition pyaudio pyttsx3`
3. `python friday_bridge.py --pipe \\.\pipe\os_friday --voice` (without `--voice` you type phrases instead of speaking).
4. In Friday AI: `/key YOUR_KEY` once (free key: aistudio.google.com).

## Security and privacy (say this in the viva)
- Everything you ask goes to a third-party AI service. Do not send secrets.
- The API key is stored in plain text in AI.CFG on the Friday disk; anyone with the disk image can read it.
- The AI can only open apps (a fixed list), it cannot run commands or change files. Replies are never executed.
- TLS certificates are checked against the 122 roots in /CA.PEM when `tlsverify on`.
- Speech recognition (SpeechRecognition + Google) happens on the host PC, not inside Friday OS; the OS only ever sees text.

## Testing
`make test` = 44 cases. The AI cases run against a mock OpenAI-style API on the host (python https server with a private CA that the guest trusts): auth header, JSON body, history, escapes/unicode, `/crash` and `/file` content, Notepad Ctrl+J prompt, voice round trip over a QEMU second serial port, bridge phrase routing.

## NOT verified (be honest about it)
A real AI service (default host/path/model names, `reasoning_effort`), VirtualBox, a real microphone and speech recognition, pyttsx3 speaking, the Windows named-pipe branch of the bridge, non-English text (only ASCII reaches the OS), answers over 5 KB, Writer/Sheets/Slides (no Ask AI there).

## Possible viva questions
- *How does the OS talk to the AI?* HTTPS POST from my own TCP/TLS 1.3 stack; JSON built and parsed by hand in C (no libc).
- *Why does the chat not freeze the desktop?* The request runs on a kernel worker thread; the window polls a job state.
- *Where does voice recognition run?* On the host PC; Friday OS has no microphone driver. The serial port carries text only.
- *Can the AI harm the system?* It can only open apps from a fixed list; replies are text.
- *What if the model "thinks" too long?* Thinking models spend tokens before the visible answer; max_tokens is 2000 and `/extra` can turn thinking off for services that support it.
- *What is the weakest part?* Not yet tested with a real service and a real microphone.
