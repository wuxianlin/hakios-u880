# The tablet's firmware

What the small image puts in `/fw/`, taken read-only off the Alldocube U880 itself (Android, with root), as the dodge repository keeps
its phone's: a build works out of the box.  Qualcomm's and Alldocube's files are theirs; they are here for this tablet's boot and for
nothing else.

| Group (`firmware/u880/`) | What | Where it is on the tablet |
| --- | --- | --- |
| `adsp2.b00…b30`, `adsp2_dtb.*`, `adspr.jsn`, `adspua.jsn`, `adsps.jsn` | The audio DSP's firmware: the speakers', the microphones', the sensors' domain | `/vendor/firmware_mnt/image/` |
| `wpss.*`, `bdwlan.elf`, `regdb.bin` | The Wi-Fi radio's (the WCN6750) | `/vendor/firmware_mnt/image/qca6750/` |
| `gen71100_gmu.bin`, `gen71100_sqe.fw`, `gen71100_zap.mbn` | The GPU's (the Adreno 732) | `/vendor/firmware/` |
| `vpu30_2v.mbn` | The video decoder's (the Iris VPU: signed for the SoC, in no public firmware set) | `/vendor/firmware/` |
| `aw882xx_acf.bin` | The speakers' amplifiers' (the AW88261) | `/vendor/firmware/` |
| `novatek_ts_fw_u880.bin` | The touch screen's | `/vendor/firmware/` |
| `msbtfw12.mbn`, `msnv12.bin` | The Bluetooth controller's (the WCN6750) | `/vendor/bt_firmware/image/` |
| `battmgr.jsn` | The battery manager's configuration, of the audio DSP's GLINK | made of the tablet's files (`tools/`) |
| `camera-ov13b10.tab`, `camera-gc05a2.tab` | The two cameras' tables, made of the tablet's own tuning files | `tools/camera-u880-3/` |
| `sensors-tree/` | What the audio DSP's sensors domain reads through us: the shell and the drivers of `/vendor/dsp/adsp`, the configuration of `/vendor/etc/sensors`, the board's facts of `/sys/devices/soc0`, and the manifest | `/vendor/dsp/adsp/`, `/vendor/etc/sensors/`; **the registry of a tablet's own calibration is never kept here** (`sensors-tree/mnt/`: read off each tablet by `pull.sh --write`, into `build/`) |

## Reading the firmware again

```sh
firmware/pull.sh          # every file against the tablet's: "25 as the tablet's in these directories, 58 differ", said one a line
firmware/pull.sh --write  # and the tablet's copies laid over firmware/u880/
```

With root the files are copied into `/data/local/tmp` on the tablet (the one place anything is written there, removed at once) and
`adb pull` brings them over.  Not `adb exec-out su -c cat`: that goes through a terminal, which turns every line's end into two
bytes, and a binary comes out changed.

**What the first reading said (2026-12-21, the tablet on U880_B14_V3.0L.1_0213):** 25 of the repository's files are as the tablet's
in these directories; **58 differ** -- the GPU's three, the Wi-Fi's, the audio DSP's images and the Bluetooth controller's.  They were
laid in on 2026-12-03 and the system runs with them (the GPU through its zap shader, the Wi-Fi joining, the speakers sounding); the
port's notes of that day say where each came from, and **that is to be written here before anything is replaced**: the tablet's
directories hold another build of them, and which is the one to keep is the port's decision, not the script's.
