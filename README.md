# CF-19 Front Bezel Buttons on Linux (Artix/OpenRC, kernel 6.6 to 7.3+)

Getting the four extra front-bezel buttons working on a Panasonic
Toughbook CF-19 (brightness already worked out of the box via the
mainline `panasonic_laptop` driver -- this covers the other four:
**Security/lock**, **Rotate**, **Enter**, and **Input Panel**).

Tested on: Artix Linux (OpenRC), kernels `6.18.9-artix1-2` (v1.0) and
`7.3.8-artix1-1` (v1.1), LXQt/Openbox. Should generalize to any distro
with minor path adjustments.

> **Kernel 7.3 broke v1.0 (Dec 2026).** Linux 7.3 removed the old
> `struct acpi_driver` interface the original driver was built on, so the
> DKMS rebuild fails on the kernel upgrade and the buttons stop working.
> The driver in this repo is now **v1.1**, ported to a platform driver.
> It needs kernel 6.6 or newer. If you installed v1.0, see
> [Upgrading from v1.0](#upgrading-from-v10). For kernels older than 6.6,
> use the v1.0 source from commit `c5673f5`.

## TL;DR

1. Two of the five physical elements on the bezel are handled by the
   in-tree `panasonic_laptop` driver (brightness rocker). The other
   four sit on a *separate* ACPI device (`MAT001F`/`MAT0020`) that
   has **no driver bound to it at all** on stock kernels -- that's
   why they silently do nothing.
2. [Heiher's `panasonic-hbtn` driver](https://github.com/hevz/panasonic-hbtn)
   (2012, GPLv2) targets exactly that ACPI device. It needed two small
   patches to build against 6.x kernels, and then a port to a platform
   driver for 7.3+ -- see [`driver/panasonic-hbtn.c`](driver/panasonic-hbtn.c)
   and the notes below.
3. Once loaded, the driver exposes a normal `/dev/input/eventX` device
   generating real key events (`KEY_SCREENLOCK`, `KEY_DIRECTION`,
   `KEY_ENTER`, `KEY_KEYBOARD`) -- but nothing *acts* on them yet.
4. [`daemon/panasonic-hbtn-daemon.py`](daemon/panasonic-hbtn-daemon.py)
   reads that device directly (bypassing any X/Wayland-specific
   keysym mapping headaches) and runs real actions: lock the screen,
   rotate the display, toggle an on-screen keyboard.
5. **Install it via DKMS, not a plain `.ko` copy** -- see the warning
   section below. This bit us on the very first kernel upgrade.

## How we diagnosed it

- `cat /proc/bus/input/devices` showed the mainline `panasonic_laptop`
  driver bound and working (explains why brightness worked).
- Listening on that device with `evtest` while pressing the other
  buttons produced **zero events** -- so nothing at the OS level was
  even seeing them.
- Checking `/sys/bus/acpi/devices/` for Panasonic-prefixed (`MAT00xx`)
  ACPI HIDs showed **two additional devices with no driver bound**:
  `MAT001F` and `MAT0021`. That's the smoking gun -- there was no
  missing config, no permissions issue, just literally no driver
  claiming that hardware.
- Heiher's `panasonic-hbtn` project targets those exact ACPI IDs.

## Use DKMS, not a plain install

**Update, one kernel upgrade later:** the first version of this guide
installed the compiled `.ko` directly into
`/lib/modules/$(uname -r)/extra/`. That works fine until your next
kernel upgrade -- at which point the module silently doesn't exist
for the new kernel anymore (no error, no crash, the buttons just stop
working again and `panasonic-hbtn-daemon` crash-loops because its
target input device is gone). Same failure class as any other
out-of-tree kernel module without DKMS -- it's not specific to this
driver.

**Use the DKMS setup in [`dkms/`](dkms/) instead** -- it makes the
module rebuild itself automatically on every future kernel update via
your distro's DKMS pacman/dpkg hooks, no manual intervention needed.

```bash
sudo pacman -S dkms          # or apt install dkms, etc.
sudo mkdir -p /usr/src/panasonic-hbtn-1.1
sudo cp driver/panasonic-hbtn.c dkms/dkms.conf dkms/Makefile /usr/src/panasonic-hbtn-1.1/
sudo dkms add -m panasonic-hbtn -v 1.1
sudo dkms build -m panasonic-hbtn -v 1.1
sudo dkms install -m panasonic-hbtn -v 1.1
sudo modprobe panasonic-hbtn
```

Verify your distro actually has the DKMS kernel-upgrade hook installed
(this ships with the `dkms` package itself on most distros, nothing
extra to configure):
```bash
# Arch/Artix:
ls /usr/share/libalpm/hooks/ | grep dkms
# Debian/Ubuntu: dkms installs a kernel postinst hook automatically,
# check /etc/kernel/postinst.d/dkms
```

### Upgrading from v1.0

If you installed v1.0 through DKMS, the kernel 7.3 upgrade will have
printed something like `dkms install --no-depmod panasonic-hbtn/1.0 -k 7.3.x exited 10`
and the buttons will be dead after reboot. Swap it for v1.1 (works on
the kernel you're running now too, as long as it's 6.6+):

```bash
sudo dkms remove panasonic-hbtn/1.0 --all
sudo rm -rf /usr/src/panasonic-hbtn-1.0
sudo mkdir -p /usr/src/panasonic-hbtn-1.1
sudo cp driver/panasonic-hbtn.c dkms/dkms.conf dkms/Makefile /usr/src/panasonic-hbtn-1.1/
sudo dkms add -m panasonic-hbtn -v 1.1
sudo dkms build -m panasonic-hbtn -v 1.1
sudo dkms install -m panasonic-hbtn -v 1.1
sudo modprobe -r panasonic_hbtn; sudo modprobe panasonic_hbtn
sudo rc-service panasonic-hbtn-daemon restart   # or: systemctl restart ...
```

The input device name and key codes are the same, so the daemon doesn't
need any changes.

If you already did the plain-install method from an earlier version
of this guide, clean it up first so there isn't a stale duplicate:
```bash
sudo rm /lib/modules/$(uname -r)/extra/panasonic-hbtn.ko*
sudo depmod -a
```

The rest of this section (building/patching the source) is still
relevant background if you want to understand why it needed patches
-- the DKMS steps above use the exact same patched source, just
managed properly.

## Building the driver

### v1.1: kernel 7.3 and newer

Linux 7.3 dropped `struct acpi_driver` and `acpi_bus_register_driver()`
completely, so v1.0 fails with errors like
`storage size of 'acpi_pcc_driver' isn't known` and
`implicit declaration of function 'acpi_bus_register_driver'`.

The kernel already creates a platform device for the `MAT001F` ACPI
node (`/sys/bus/platform/devices/MAT001F:00`), so v1.1 is a
`platform_driver` that matches it through `.acpi_match_table`, gets the
ACPI companion in `probe()`, and installs the notify handler itself with
`acpi_dev_install_notify_handler()`. The two `strcpy()` calls that set
the ACPI device's name and class were dropped (those fields are gone in
7.3 and they were cosmetic anyway). Everything the daemon depends on is
unchanged: same input device name, same key map, same netlink events.

### v1.0: the original 6.x patches

The original 2012 source doesn't compile as-is against a modern
kernel. Two mechanical fixes were needed for 6.x (v1.1 builds on top
of these):

```diff
- static int acpi_pcc_hbtn_remove(struct acpi_device *device)
+ static void acpi_pcc_hbtn_remove(struct acpi_device *device)
  {
      struct pcc_acpi *pcc = acpi_driver_data(device);
      if (!device || !pcc)
-         return -EINVAL;
+         return;
      acpi_pcc_destroy_input(pcc);
      kfree(pcc);
-     return 0;
  }
```
(the `.ops.remove` callback in `struct acpi_driver` changed from
returning `int` to `void` around kernel 5.9+)

and removing calls to `sparse_keymap_free()`, which no longer exists
-- keymap teardown is handled automatically now via devres when you
call `sparse_keymap_setup()`.

```bash
cd driver/
make
sudo insmod panasonic-hbtn.ko   # temporary, test before installing
```

Verify it bound correctly:
```bash
readlink -f /sys/bus/platform/devices/MAT001F:00/driver
# v1.1 should print: /sys/bus/platform/drivers/panasonic-hbtn
# (v1.0 bound the ACPI device instead:
#  /sys/bus/acpi/devices/MAT001F:00/driver -> .../Panasonic Tablet Button Support)
```

Verify events actually fire (find the right event number from
`/proc/bus/input/devices`, look for "Panasonic Tablet Button Support"):
```bash
sudo evtest /dev/input/eventN
# press buttons, you should see Event: ... type 1 (EV_KEY) lines
```

**For permanent installation, skip straight to the DKMS section above
-- don't manually copy the `.ko` into `/lib/modules/`.**

## The action daemon

The kernel module alone just generates key events -- it doesn't lock
your screen or rotate anything by itself. `daemon/panasonic-hbtn-daemon.py`
reads `/dev/input/eventX` directly (found dynamically by device name,
so the event number doesn't need to be hardcoded) and shells out to:

- **Security button** -> `i3lock` (swap for your locker of choice)
- **Rotate button** -> `xrandr --output <OUTPUT> --rotate <next>`,
  cycling normal -> right -> inverted -> left
- **Input Panel button** -> toggles `onboard` on-screen keyboard
- **Enter** -> no action needed, it's already a real key

Two gotchas this script works around, worth knowing if you adapt it:

1. **Finding `XAUTHORITY`**: the daemon runs as root (no desktop
   session), but the action commands need to run *as* your user
   against *your* X session. There's no reliable static path for
   this across display managers -- the script finds it by scanning
   `/proc/*/environ` for a process that already has both `DISPLAY`
   and `XAUTHORITY` set (e.g. your window manager process): Note this
   value changes every login session (a fresh `/tmp/xauth_XXXXXX`
   file each time), which is exactly why a static path won't work --
   the daemon has to rediscover it at runtime, every time it starts.
2. **Detecting current rotation from `xrandr --query`**: don't just
   search the output line for the words "normal"/"right"/etc. --
   `xrandr` always prints a reference list of all four rotation names
   at the end of every connected-output line, so a naive substring
   search always matches. The actual current rotation word (if not
   "normal") appears *between* the resolution/offset and the opening
   `(` of that reference list -- see the regex in `current_rotation()`.
3. **Debounce**: these are old mechanical switches and can generate
   multiple rapid press events from a single physical press. The
   daemon ignores repeat events on the same key within 0.6s.

Edit `TARGET_USER` and `OUTPUT` (get yours from `xrandr --query`) at
the top of the script for your system.

### Running it as a service -- OpenRC

```bash
sudo install -m 0755 daemon/panasonic-hbtn-daemon.py /usr/local/bin/
sudo install -m 0755 service/panasonic-hbtn-daemon.openrc /etc/init.d/panasonic-hbtn-daemon
sudo rc-update add panasonic-hbtn-daemon default
sudo rc-service panasonic-hbtn-daemon start
```

### Running it as a service -- systemd

Not tested on the reference system (OpenRC), but a minimal unit would
look like:
```ini
[Unit]
Description=Handles Panasonic CF-19 front bezel button actions
After=multi-user.target

[Service]
ExecStart=/usr/local/bin/panasonic-hbtn-daemon.py
Restart=on-failure

[Install]
WantedBy=multi-user.target
```

## If you're on LXQt: check your lock-screen shortcut too

If your desktop is LXQt (its default WM is Openbox, so `ps aux` will
just show `openbox` -- easy to miss that LXQt is actually running the
show), check `~/.config/lxqt/globalkeyshortcuts.conf` for a
`lockscreen` entry. By default it's often bound to something like
`Exec=xdg-screensaver, lock`, which fails with:

```
Failed to run "xdg-screensaver lock". Ensure you have a
locker/screensaver compatible with xdg-screensaver installed
and running.
```

`xdg-screensaver` only knows how to drive `xscreensaver`, `xautolock`,
or a DE-specific screensaver daemon (gnome-screensaver,
kscreenlocker, light-locker...) -- it has no concept of a bare locker
like `i3lock` that just runs and exits, so it fails if none of those
are installed/running. Simplest fix, and what keeps this consistent
with the Security-button binding above: point the shortcut at your
locker directly instead:

```
Exec=i3lock
```

then restart `lxqt-globalkeysd` (it caches the config on launch, a
plain file edit won't take effect until it restarts):
```bash
pkill lxqt-globalkeysd
DISPLAY=:0 XAUTHORITY=<your current xauth file> lxqt-globalkeysd &
```
(alternative: install `light-locker` instead, which registers itself
as `xdg-screensaver`-compatible and leaves the shortcut as-is -- more
moving parts, but zero config changes.)

## Identifying your buttons

Per the official Panasonic CF-19 reference manual, the front bezel
has five elements total:

| Element | Icon | Handled by |
|---|---|---|
| Brightness | sun rocker | mainline `panasonic_laptop` driver (works out of the box) |
| Input Panel | keyboard | this project (`KEY_KEYBOARD`) |
| Enter | - | this project (`KEY_ENTER`) |
| Rotation | rotate arrows | this project (`KEY_DIRECTION`) |
| Security | padlock/shield (Ctrl+Alt+Del on Windows) | this project (`KEY_SCREENLOCK`) |

## See also

- [cf19-wifi-rfkill-fix](https://github.com/mjdeiter/cf19-wifi-rfkill-fix):
  if you put a newer Wi-Fi card in a CF-19 and it comes up hard-blocked
  on every boot until you flip the wireless switch, that repo fixes it.

## Credits

- Original driver: [Heiher](https://github.com/heiher), 2012, GPLv2.
  Mirrors also exist at
  [hevz/panasonic-hbtn](https://github.com/hevz/panasonic-hbtn) and
  a few other forks.
- Background pointer to this driver's existence via
  [Bob Johnson's Computer Stuff blog](https://www.bobjohnson.com/blog/adventures-with-linux-xubuntu-on-a-toughbook-cf18/).

## License

The driver (`driver/`) is GPLv2, per the original author. The daemon
and service files in this repo are provided as-is, MIT-style, do
whatever you want with them.
