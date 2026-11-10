# Friday OS ko real PC par chalana (USB stick se)

Zaroori: UEFI wala PC (2012 ke baad ke zyada tar). Isme koi installer nahi hai, OS pendrive se hi chalta hai.

## 1. Pendrive banao
- Pendrive 1 GB+ (isme ka sab data mit jayega).
- `friday.img` (VDI nahi) ko likho:
  - Windows: **Rufus** -> device chuno -> SELECT me `friday.img` -> "DD Image" mode -> START.
    Ya **balenaEtcher**: Flash from file -> `friday.img` -> pendrive -> Flash.
  - Linux/WSL: `sudo dd if=build/friday.img of=/dev/sdX bs=4M status=progress && sync` (`sdX` galat likha to apni disk mit jayegi).
- `friday.img` banane ke liye: `make` (repo me) ya VDI se `qemu-img convert -f vdi -O raw friday.vdi friday.img`.

## 2. PC ki settings
- Boot mode **UEFI** (Legacy/CSM nahi).
- **Secure Boot OFF** (Limine unsigned hai).
- Boot menu kholo (F12 / F9 / Esc / F2) -> "UEFI: <pendrive>".
- Pendrive **seedhe PC ke USB port** me lagao (hub ya USB extender me nahi). Rear/blue (USB 3) port best hai.

## 3. Kya kaam karega (abhi)
- USB keyboard + mouse (seedhe PC ke port me), USB pendrive se files padhna/likhna, NVMe/SATA disk, e1000 ethernet.
- Wi-Fi, Realtek LAN, laptop touchpad (I2C), hub ke peeche ki devices: abhi nahi.

## 4. Kuch na chale to
Mujhe ye batao (photo/screenshot theek hai):
1. Kaha tak gaya: UEFI ne pendrive dikhayi? Limine/black screen? Desktop aaya?
2. Desktop aaye par keyboard/mouse na chale -> Terminal khol sako to `usb` likho.
3. Terminal me `bootlog` likho (poora boot log dikhata hai). `bootlog save` se `BOOTLOG.TXT` disk par save hota hai; pendrive doosre PC me laga kar file bhej do.
4. PC ka model aur USB port ka type (USB 2/3).

Real hardware par ab tak kuch bhi test nahi hua (sirf QEMU), isliye pehli koshish me dikkat aana normal hai.
