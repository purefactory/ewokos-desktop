@export TZ=CST-8
@/bin/ipcserv /drivers/logd  /dev/log
@/bin/ipcserv /drivers/virt/ttyd /dev/tty0
@/bin/ipcserv /sbin/sessiond
@/bin/bgrun /bin/session -r -t /dev/tty0

@/bin/ipcserv /drivers/displaymand
@/bin/ipcserv /drivers/virt/fbdisplayd /dev/disp0
# standard EwokOS font stack (fontd + libfont + FreeType); libdui loads the
# desk font manifest /etc/desk/fonts.json (default: Sarasa Mono SC).
# -l -h: light auto-hinting snaps horizontal stems & baselines crisply to the
# pixel grid while preserving exact horizontal glyph advances.
@/bin/ipcserv /drivers/fontd -l -h

@/bin/ipcserv /drivers/timerd
@/bin/ipcserv /drivers/timed /dev/time
@/bin/ipcserv /drivers/virt/powerd /dev/power0
@/bin/ipcserv /drivers/virt/keybd /dev/keyb0
@/bin/ipcserv /drivers/vkeybd /dev/vkeyb
@/bin/ipcserv /drivers/virt/moused /dev/mouse0
@/bin/ipcserv /drivers/nulld /dev/null
@/bin/ipcserv /drivers/piped /dev/pipe0
@/bin/ipcserv /drivers/ramfsd /tmp
# hardware 2D/3D GPU offload (/dev/g2d), virtio-sound (/dev/sound0),
# and CoreAudio-style multi-stream system audio mixer (/dev/audio -> /dev/sound0)
@/bin/ipcserv /drivers/virt/g2dd /dev/g2d
@/bin/ipcserv /drivers/virt/snd /dev/sound0
@/bin/ipcserv /drivers/audiod /dev/audio
# network stack + SSH daemon for LAN accessibility.
@/bin/ipcserv /drivers/virt/net /dev/eth0
@/bin/ipcserv /drivers/netd /dev/net0 /dev/eth0
@/bin/bgrun /sbin/sshd

# Desk Protocol stack (does not touch any existing EwokOS source):
# deskd mounts /dev/desk, takes /dev/disp0 and /dev/mouse0 + /dev/keyb0.
# deskd is only the compositor and window manager; it draws no desktop.
@/bin/ipcserv /drivers/deskd /dev/desk
# X-to-Desk compatibility bridge (XWayland-style): mounts /dev/x over libdesk
# so unmodified legacy EwokOS X apps (xtheme, calculator, xterm, ...) run natively.
@/bin/ipcserv /drivers/xdeskd /dev/x

# Pure per-app isolated NSH architecture (Zygote COW read-only sharing):
# `/bin/deskhold` supervises `/bin/nsh --zygote`, which holds a single shared
# physical copy of the 26.8 MiB read-only ELF segment and COW-forks:
# 1) Privileged Session Shell (`/bin/nsh --shell`): authenticated by exact
#    `(pid, uuid)` in `/tmp/nsh.shell.pid` to own desktop chrome, WM policy,
#    and insets.
# 2) Strictly isolated per-app NSH processes: every user app launched via
#    `sys.launch` or CLI `/bin/nsh <app>` runs in its own unprivileged OS
#    process (`WANT_TOUCH` only; zero SHELL/CAPTURE/INPUT_INJECT privilege)
#    and exits cleanly when its window closes so the kernel reclaims 100% of
#    its heap & SHM.
# init blocks on `/bin/deskhold` forever so `/etc/init.rd` (legacy X) never runs.
@/bin/deskhold
