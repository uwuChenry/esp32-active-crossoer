"""Turn an MP3 into the image the firmware plays from the "music" flash partition.

    python tools/make_music_bin.py music/song.mp3            -> music/music.bin

The image is a 16-byte header (magic "MUS1", MP3 length, sample rate, 0)
followed by the MP3 frames. ID3v2/ID3v1/APE tags are stripped so embedded album
art can't be mistaken for audio frames.
"""

import argparse
import struct
import sys
from pathlib import Path

PARTITION_SIZE = 0x5F0000          # must match partitions.csv
HEADER = struct.Struct("<4sIII")

BITRATES = {  # kbps, Layer III
    "mpeg1": [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320],
    "mpeg2": [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160],
}
RATES = {3: [44100, 48000, 32000], 2: [22050, 24000, 16000], 0: [11025, 12000, 8000]}


def parse_frame(data, i):
    """Return (frame_len, sample_rate, channels) for a Layer III frame at i, or None."""
    if i + 4 > len(data) or data[i] != 0xFF or (data[i + 1] & 0xE0) != 0xE0:
        return None
    ver = (data[i + 1] >> 3) & 3          # 3 = MPEG1, 2 = MPEG2, 0 = MPEG2.5
    layer = (data[i + 1] >> 1) & 3        # 1 = Layer III
    br_idx = data[i + 2] >> 4
    sr_idx = (data[i + 2] >> 2) & 3
    pad = (data[i + 2] >> 1) & 1
    mode = data[i + 3] >> 6               # 3 = mono
    if ver == 1 or layer != 1 or br_idx in (0, 15) or sr_idx == 3:
        return None
    sr = RATES[ver][sr_idx]
    if ver == 3:
        length = 144000 * BITRATES["mpeg1"][br_idx] // sr + pad
    else:
        length = 72000 * BITRATES["mpeg2"][br_idx] // sr + pad
    return length, sr, 1 if mode == 3 else 2


def strip_tags(data):
    start, end = 0, len(data)
    if data[:3] == b"ID3":
        size = (data[6] << 21) | (data[7] << 14) | (data[8] << 7) | data[9]
        footer = 10 if data[5] & 0x10 else 0
        start = 10 + size + footer
    if end - start >= 128 and data[end - 128:end - 125] == b"TAG":
        end -= 128
    if end - start >= 32 and data[end - 32:end - 24] == b"APETAGEX":
        ape_size = struct.unpack_from("<I", data, end - 20)[0]
        end -= ape_size + (32 if data[end - 32 + 23] & 0x80 else 0)
    return data[start:end]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("mp3", type=Path)
    ap.add_argument("-o", "--out", type=Path, help="default: music.bin next to the mp3")
    args = ap.parse_args()

    data = strip_tags(args.mp3.read_bytes())

    # Find the first real frame: it must be followed by another valid frame.
    first = None
    for i in range(min(len(data), 1 << 20)):
        f = parse_frame(data, i)
        if f and parse_frame(data, i + f[0]):
            first = i
            break
    if first is None:
        sys.exit("error: no MPEG-1/2 Layer III frames found - is this really an MP3?")

    length, sr, ch = parse_frame(data, first)
    mp3 = data[first:]
    max_len = PARTITION_SIZE - HEADER.size
    if len(mp3) > max_len:
        sys.exit(f"error: {len(mp3) / 1e6:.1f} MB is bigger than the {max_len / 1e6:.1f} MB "
                 f"music partition. Re-encode at a lower bitrate (e.g. 160 kbps).")

    out = args.out or args.mp3.with_name("music.bin")
    out.write_bytes(HEADER.pack(b"MUS1", len(mp3), sr, 0) + mp3)

    br_kbps = (length * 8 * sr) / (1152 if sr >= 32000 else 576) / 1000
    print(f"{args.mp3.name}: {sr} Hz, {'mono' if ch == 1 else 'stereo'}, "
          f"~{br_kbps:.0f} kbps first frame, {len(mp3) / 1e6:.2f} MB "
          f"({100 * len(mp3) / max_len:.0f}% of partition)")
    print(f"wrote {out}")


if __name__ == "__main__":
    main()
