# STM32H5 FDCAN Bootloader – CAN Flasher

`can_flasher.py` programs an application (`.bin` or `.hex`) into an STM32H563 through the
FDCAN OpenBootloader (AN5405 style protocol).

- CAN FD with bitrate switching: **500 kbit/s nominal, 2 Mbit/s data**
- Standard 11-bit IDs: the command frame ID is the opcode, the payload is in the data field
- The application address is **dynamic**: it is stored in a boot descriptor that the flasher
  writes after every successful update and the bootloader reads on every reset

---

## 1. Install

```bash
python3 -m venv venv
source venv/bin/activate
pip install python-can intelhex
```

Check the CAN adapter shows up (Linux, SocketCAN / gs_usb adapters):

```bash
ip link show            # look for can0
```

---

## 2. CAN link up / down

### Bring the link UP (FD mode, 500 k / 2 M)

```bash
sudo ip link set can0 down
sudo ip link set can0 up type can bitrate 500000 sample-point 0.8 \
     dbitrate 2000000 dsample-point 0.8 fd on
```

### Bring the link DOWN

```bash
sudo ip link set can0 down
```

### Restart the link (do this after a failed attempt)

gs_usb adapters do not support automatic bus-off restart, so reset the link manually:

```bash
sudo ip link set can0 down
sudo ip link set can0 up type can bitrate 500000 sample-point 0.8 \
     dbitrate 2000000 dsample-point 0.8 fd on
```

### Check link status and error counters

```bash
ip -details -statistics link show can0
```

Healthy: `state ERROR-ACTIVE`, `fd on`, `bitrate 500000`, `dbitrate 2000000`,
and `bus-errors` / `bus-off` staying at 0.

### Watch the bus

```bash
candump -x can0            # all frames, with FD / BRS flags
candump -e can0            # include error frames (e.g. "no ACK")
candump -t d can0          # with time deltas
```

### Send a raw test frame (FD + BRS, 1 data byte)

```bash
cansend can0 000##100      # Get command (ID 0x00)
```

### Virtual bus (no hardware, for testing the script only)

```bash
sudo modprobe vcan
sudo ip link add dev vcan0 type vcan
sudo ip link set up vcan0
sudo ip link set vcan0 down      # remove with: sudo ip link del vcan0
```

---

## 3. Flasher commands

All commands take the CAN options `-i socketcan -c can0`. The bitrate is set by `ip link`,
so `-b` / `--data-bitrate` only need to match it.

### Read chip details

```bash
python can_flasher.py info -i socketcan -c can0
```

Expected: protocol version `0x10`, the command list, product ID `0x0484` (STM32H56x/H57x).

### Flash an application (erase → write → verify → boot descriptor → Go)

```bash
# HEX file: addresses come from the file
python can_flasher.py flash app.hex -i socketcan -c can0 \
       --bootloader-end 0x08100000 --wait 15

# BIN file: give the load address (must be 8 KB sector aligned)
python can_flasher.py flash app.bin --base 0x08100000 -i socketcan -c can0 \
       --bootloader-end 0x08100000 --wait 15
```

`--wait 15` keeps trying for 15 s, so you can start the command and then **reset the board**
inside the bootloader's connect window (see section 4).

`--bootloader-end` makes the script refuse to erase any sector below that address.

### Read memory

```bash
python can_flasher.py read 0x08100000 256 dump.bin -i socketcan -c can0
```

### Jump to an address (Go)

```bash
python can_flasher.py go 0x08100000 -i socketcan -c can0
```

### Erase sectors

```bash
# sector numbers count from 0x08000000, 8 KB each (0x08100000 = sector 128)
python can_flasher.py erase sectors 128 129 130 -i socketcan -c can0
```

### Boot descriptor (dynamic application address)

```bash
python can_flasher.py bootcfg show  -i socketcan -c can0   # address, size, CRC
python can_flasher.py bootcfg clear -i socketcan -c can0   # bootloader stays in boot mode
```

---

## 4. Options

### Common

| Option | Default | Meaning |
|---|---|---|
| `-i`, `--interface` | `socketcan` | python-can interface |
| `-c`, `--channel` | `can0` | CAN channel |
| `-b`, `--bitrate` | `500000` | nominal bitrate (SocketCAN: set via `ip link`) |
| `--data-bitrate` | `2000000` | data bitrate |
| `--wait N` | `0` | keep trying for N seconds so you can reset the board |
| `--cfg-addr` | `0x081FE000` | boot descriptor sector (last 8 KB sector of bank 2) |
| `--flash-base` | `0x08000000` | start of flash |
| `--sector-size` | `0x2000` | STM32H5 sector size |
| `--timeout` | `1.0` | reply timeout (s) |
| `--erase-timeout` | `60` | erase timeout (s) |
| `--rx-id` | any | only accept replies with this CAN ID |
| `-v`, `--verbose` | off | print every TX / RX frame |

### `flash`

| Option | Default | Meaning |
|---|---|---|
| `--base` | `0x08000000` | load address (only for `.bin`) |
| `--erase` | `sectors` | `sectors`, `none` (see warning below) |
| `--bootloader-end` | none | refuse to erase sectors below this address |
| `--chunk` | `256` | bytes per write command (max 256) |
| `--align` | `16` | flash programming unit (16 on STM32H5) |
| `--no-verify` | off | skip read-back verification |
| `--no-go` | off | do not jump to the application afterwards |
| `--go-addr` | image start | jump to a different address |
| `--no-bootcfg` | off | do not write the boot descriptor |
| `--no-crc-check` | off | bootloader will not verify the image CRC at boot |

> **Warning:** do not use `--erase global`, `bank1` or `bank2` (or `erase global|bank1|bank2`)
> with the current firmware. Mass erase is not implemented correctly in the bootloader and
> would also wipe the bootloader itself. Use sector erase.

---

## 5. How booting works

1. After reset the bootloader initialises FDCAN and waits **1 s** for any CAN frame.
2. A frame arrives → it stays in the bootloader and answers commands.
3. No frame, and a valid boot descriptor + application exist → it jumps to the application.
4. The bootloader also stays if the application requested it, by writing the magic value
   and resetting:

```c
__HAL_RCC_RTC_CLK_ENABLE();
HAL_PWR_EnableBkUpAccess();
TAMP->BKP0R = 0xB00710ADU;
NVIC_SystemReset();
```

### Boot descriptor (32 bytes at `0x081FE000`)

Magic `'BCFG'`, version, application address, size, image CRC32, flags and a CRC of the
descriptor itself. The flasher erases it **first**, then updates the app, and writes the new
descriptor **last**, so an interrupted update leaves the board in boot mode instead of
starting a half-written application.

---

## 6. Typical workflow

```bash
# 1. link up
sudo ip link set can0 down
sudo ip link set can0 up type can bitrate 500000 sample-point 0.8 dbitrate 2000000 dsample-point 0.8 fd on

# 2. start the flasher, then press reset on the board
python can_flasher.py flash app.hex -i socketcan -c can0 --bootloader-end 0x08100000 --wait 15

# 3. check what the bootloader will start
python can_flasher.py bootcfg show -i socketcan -c can0

# 4. link down when finished
sudo ip link set can0 down
```

---

## 7. Application requirements

- Linked at the address you flash (8 KB aligned, for example `0x08100000`) and ending before
  `0x081FE000`; in the linker script use `FLASH ORIGIN = 0x08100000, LENGTH = 1016K`.
- The vector table must follow the address it runs from. In the app's `SystemInit`, use the
  linker's table instead of a fixed offset:

```c
extern uint32_t g_pfnVectors[];
SCB->VTOR = (uint32_t)g_pfnVectors;
```

---

## 8. Troubleshooting

| Symptom | Likely cause / action |
|---|---|
| `Timeout waiting for the bootloader` + `CAN error frame(s) seen` | Nobody ACKs: wrong bitrate, adapter not in FD mode, wiring / 120 Ω termination, transceiver off, or the board is not running the bootloader. Check `ip -details link show can0`. |
| Timeout, no error frames | Bootloader is not processing commands (not in its connect window). Use `--wait 15` and reset the board. |
| `NACK received` | Command rejected: protection check failing, address outside flash, or erase refused. Run with `-v`. |
| `Verify failed at 0x...` | Sector not erased or a write failed. Check that `Erase` is enabled in the bootloader's flash descriptor. |
| `Image overlaps the boot descriptor sector` | App is too large or at the wrong address; keep it below `0x081FE000`. |
| `Application address ... must be sector aligned` | Link the app at a multiple of `0x2000`. |
| App flashed but LED does not toggle | Vector table (`VTOR`) not pointing at the app, or the HAL tick is not running. See section 7. |
| Adapter stops after errors | `sudo ip link set can0 down` then bring it up again (section 2). |
| Bootloader never starts the app | Descriptor missing or invalid: run `bootcfg show`; image CRC mismatch also blocks it. |

Never send the Readout Protect / Unprotect commands (`0x82`, `0x92`) to this firmware.

---

xxd -l 8 app_slotA.bin
python3 ota_flasher.py flash app_slotA.bin -i socketcan -c can0 --wait 15

python3 ota_flasher.py status -i socketcan -c can0

## 9. Files

| File | Purpose |
|---|---|
| `can_flasher.py` | the flasher |
| `main.c` | bootloader main: clock, boot decision, dynamic app address, jump |
| `README.md` | this file |
