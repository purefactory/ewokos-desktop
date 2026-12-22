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
# network stack (optional for future network apps).
@/bin/ipcserv /drivers/virt/net /dev/eth0
@/bin/ipcserv /drivers/netd /dev/net0 /dev/eth0

# Desk Protocol stack (does not touch any existing EwokOS source):
# deskd mounts /dev/desk, takes /dev/disp0 and /dev/mouse0 + /dev/keyb0.
# deskd is only the compositor and window manager; it draws no desktop.
@/bin/ipcserv /drivers/deskd /dev/desk
# X-to-Desk compatibility bridge (XWayland-style): mounts /dev/x over libdesk
# so unmodified legacy EwokOS X apps (xtheme, calculator, xterm, ...) run natively.
@/bin/ipcserv /drivers/xdeskd /dev/x

# Separated pure-EwokOS native NSH architecture (Stage 5 process isolation):
# 1) Unprivileged App Daemon (/bin/nsh --app-daemon): connects with WANT_TOUCH
#    only (no SHELL / CAPTURE / INPUT_INJECT privileges) and hosts user apps
#    launched from the shell or /tmp/nsh.queue.
# 2) Privileged Session Shell (/bin/nsh --shell): reads /etc/desk/session.json
#    (default: /apps/desktop; mobile peer: /apps/desktop-mobile) and connects
#    with DESK_CONN_FLAG_SHELL to own desktop chrome, WM policy, and insets.
@/bin/bgrun /bin/nsh --app-daemon
@/bin/bgrun /bin/nsh --shell

# take over the boot: init blocks here forever on /bin/deskhold so /etc/init.rd
# (legacy X / startx stack) never runs. NOT a long sleep: EwokOS libc
# sleep(n)=usleep(n*1e6) wraps at 32 bits (~276 s) and would return.
@/bin/deskhold
