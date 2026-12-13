# GPU Hotspot Limiter (AMD / Linux)

A lightweight C (C11 / POSIX) utility for Linux that monitors the **hotspot (junction)** temperature of AMD GPUs via `sysfs` (`hwmon`) and dynamically lowers the GPU graphics clock ceiling (`SCLK`) via the **OverDrive** interface (`pp_od_clk_voltage`) whenever the hotspot reaches **105 °C**.

---

## How It Works

When started, the Linux implementation (`linux/`) performs the following steps:

1. **Automatic GPU detection (`linux/gpu.c`)**
   - Scans `/sys/class/drm/card*` for a device whose `vendor` is `0x1002` (AMD).
   - Locates the matching `hwmon` directory (`/sys/class/drm/cardX/device/hwmon/hwmonY`).
   - Resolves the `temp*_label` sensors for **`junction`** (hotspot) and **`edge`**, along with `freq1_input` (current clock) and `/sys/class/drm/cardX/device/pp_od_clk_voltage`.

2. **Reading OverDrive limits (`linux/od.c`)**
   - Parses `OD_SCLK` (`0` = default minimum clock, `1` = factory default maximum clock) and `OD_RANGE` (hardware minimum and maximum `SCLK` bounds).

3. **Control loop with hysteresis (`linux/main.c`)**
   - Polls the **hotspot** temperature every **500 ms**:
     - **Hotspot ≥ 105 °C**: lowers the `SCLK` cap by **-100 MHz** per cycle (clamped to the safe `OD_RANGE` minimum).
     - **98 °C < Hotspot < 105 °C**: holds the current clock cap (`7 °C` hysteresis window).
     - **Hotspot ≤ 98 °C**: steps the clock cap back up by **+25 MHz** per cycle until it reaches the factory default maximum.
   - Applies each adjustment by writing `s 1 <MHz>` followed by `c` (commit) to `pp_od_clk_voltage`.

4. **Safe clock restoration on exit**
   - On `SIGINT` (`Ctrl+C`) or `SIGTERM` (`systemctl stop`), writes `r` (reset) followed by `c` (commit) to restore the default OverDrive clocks before exiting.

---

## Prerequisite: Enable OverDrive (`bit 14` / `0x4000`)

In the Linux `amdgpu` kernel driver, manual clock control through `pp_od_clk_voltage` requires the **`PP_OVERDRIVE_MASK`** flag—defined in the kernel as **bit 14** (`0x4000`, which is `0100 0000 0000 0000` in binary, i.e. the `0100` nibble).

Many Linux distributions leave this bit **disabled** by default in `amdgpu.ppfeaturemask`, which causes `pp_od_clk_voltage` to be missing or reject writes.

### 1. Check whether the bit is active

Check the active feature mask loaded by `amdgpu`:

```bash
cat /sys/module/amdgpu/parameters/ppfeaturemask
```

Check whether `pp_od_clk_voltage` exists and is readable:

```bash
ls -l /sys/class/drm/card*/device/pp_od_clk_voltage
cat /sys/class/drm/card*/device/pp_od_clk_voltage
```

Check programmatically whether bit `0x4000` is enabled and compute the updated mask:

```bash
python3 -c 'm = int(open("/sys/module/amdgpu/parameters/ppfeaturemask").read().strip(), 0); print(f"current=0x{m:08x} | overdrive_enabled={bool(m & 0x4000)} | with_overdrive=0x{m | 0x4000:08x}")'
```

> If `overdrive_enabled=False` (or `pp_od_clk_voltage` is missing / fails on write), add `amdgpu.ppfeaturemask` to your kernel boot parameters.

### 2. Enable `amdgpu.ppfeaturemask` in your bootloader

Common mask options:

- **Recommended (enable only bit `0x4000` on top of your current mask):** use the `with_overdrive=0x...` value printed by the Python snippet above so all other distro defaults remain unchanged.
- **Full unlock:** `amdgpu.ppfeaturemask=0xffffffff` (enables all PowerPlay features).
- **Stability-focused alternative (if `0xffffffff` causes idle freezes or multi-monitor flicker):** `amdgpu.ppfeaturemask=0xfffd7fff` (keeps the `0x4000` OverDrive bit enabled while disabling `GFXOFF` and `STUTTER_MODE`).

#### GRUB (Ubuntu, Debian, Fedora, Arch with GRUB, etc.)

1. Edit `/etc/default/grub` as root:
   ```bash
   sudo nano /etc/default/grub
   ```
2. Append `amdgpu.ppfeaturemask=0xffffffff` (or your calculated `0x...` mask) to `GRUB_CMDLINE_LINUX_DEFAULT`:
   ```ini
   GRUB_CMDLINE_LINUX_DEFAULT="quiet splash amdgpu.ppfeaturemask=0xffffffff"
   ```
3. Regenerate the GRUB config and reboot:
   - **Debian / Ubuntu / Linux Mint:**
     ```bash
     sudo update-grub
     sudo reboot
     ```
   - **Arch / Fedora / openSUSE:**
     ```bash
     sudo grub-mkconfig -o /boot/grub/grub.cfg
     # On Fedora/RHEL UEFI systems, the path is typically /boot/grub2/grub.cfg:
     # sudo grub2-mkconfig -o /boot/grub2/grub.cfg
     sudo reboot
     ```

#### systemd-boot (Arch, EndeavourOS, Pop!_OS, etc.)

- If your setup uses `/etc/kernel/cmdline`, append `amdgpu.ppfeaturemask=0xffffffff` to the kernel cmdline and regenerate your boot entries (`kernel-install` / `mkinitcpio` / `bootctl` depending on your distro).
- Otherwise, append it directly to the `options` line inside `/boot/loader/entries/*.conf` and reboot.

---

## Building and Installing

You can download the prebuilt `gpu_hotspot_limiter` binary from **GitHub Releases**, or build it from source:

```bash
make -C linux CFLAGS="-std=c11 -D_POSIX_C_SOURCE=200809L -O2 -Wall -Wextra"
```

Install the binary into `/usr/local/bin`:

```bash
chmod +x gpu_hotspot_limiter
sudo install -Dm755 gpu_hotspot_limiter /usr/local/bin/gpu_hotspot_limiter
```

*(If built from source, the compiled binary is located at `linux/gpu_hotspot_limiter`.)*

### Manual test run

Writing to `/sys/class/drm/card*/device/pp_od_clk_voltage` requires `root` privileges (unless configured with a `udev` rule), so run with `sudo`:

```bash
sudo /usr/local/bin/gpu_hotspot_limiter
```

Expected startup output:

```text
GPU PATH: /sys/class/drm/card1/device
HWMON PATH: /sys/class/drm/card1/device/hwmon/hwmon3
freq path /sys/class/drm/card1/device/hwmon/hwmon3/freq1_input
od path /sys/class/drm/card1/device/pp_od_clk_voltage
Junction path: /sys/class/drm/card1/device/hwmon/hwmon3/temp2_input
Started: target=105.0C, default_max=2699MHz, min=500MHz
```

If you see `OverDrive interface not available.`, double-check that:
1. `amdgpu.ppfeaturemask` includes bit `0x4000` (and you rebooted after changing it).
2. You are running as `root` (or have a `udev` rule granting write access to `pp_od_clk_voltage`).

---

## Running in the Background with `systemd` (`systemctl`)

To run the limiter automatically at boot and cleanly reset GPU clocks on stop/restart:

### 1. Create the service unit

Create `/etc/systemd/system/gpu-hotspot-limiter.service`:

```bash
sudo tee /etc/systemd/system/gpu-hotspot-limiter.service > /dev/null <<'EOF'
[Unit]
Description=AMD GPU Hotspot Limiter
After=multi-user.target

[Service]
Type=simple
ExecStart=/usr/local/bin/gpu_hotspot_limiter
Restart=on-failure
RestartSec=3
KillSignal=SIGTERM

[Install]
WantedBy=multi-user.target
EOF
```

> `KillSignal=SIGTERM` ensures that stopping or restarting the service triggers the program's signal handler to reset OverDrive clocks back to defaults before exiting.

### 2. Enable and manage the service

```bash
# Reload systemd unit files
sudo systemctl daemon-reload

# Enable at boot and start immediately
sudo systemctl enable --now gpu-hotspot-limiter.service

# Check service status
sudo systemctl status gpu-hotspot-limiter.service

# Stream live logs
sudo journalctl -u gpu-hotspot-limiter.service -f

# Stop the service (restores default clocks on exit)
sudo systemctl stop gpu-hotspot-limiter.service

# Restart after upgrading the binary
sudo systemctl restart gpu-hotspot-limiter.service

# Disable and stop the service
sudo systemctl disable --now gpu-hotspot-limiter.service
```

---

## Optional: Run Without `sudo` Using a `udev` Rule

If you prefer running the binary as an unprivileged user (for example, via `systemctl --user`), grant write permissions on `pp_od_clk_voltage` to the `video` group:

```bash
sudo tee /etc/udev/rules.d/99-amdgpu-od.rules > /dev/null <<'EOF'
SUBSYSTEM=="drm", KERNEL=="card[0-9]*", ATTR{device/vendor}=="0x1002", RUN+="/bin/chgrp video /sys%p/device/pp_od_clk_voltage", RUN+="/bin/chmod g+w /sys%p/device/pp_od_clk_voltage"
EOF

sudo udevadm control --reload-rules
sudo udevadm trigger
```

*(Make sure your user belongs to the `video` group: `sudo usermod -aG video "$USER"`, then log out and back in.)*

---

## References & Notes

- Official Linux kernel `amdgpu` OverDrive documentation (`pp_od_clk_voltage`): https://docs.kernel.org/gpu/amdgpu/thermal.html
- If the hotspot repeatedly reaches **105 °C** under normal workloads, consider adjusting your fan curve, improving case airflow, or repasting the GPU die (e.g., with PTM7950).
