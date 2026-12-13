"""Exercise the actual portable C scaler/muxer, then demux/decode with FFmpeg.

Windows host: the installed ESP clang emits architecture-neutral LLVM IR for
LP64. llvmlite JIT compiles it for the host (not a simulation of ESP peripherals).
Requires Python llvmlite, Clang, ffmpeg and ffprobe. Set FPV_TEST_CLANG to
choose a Clang executable other than the one on PATH. Artifacts stay in build/.
"""
import ctypes as ct
import json
import os
from pathlib import Path
import re
import subprocess as sp

os.environ["LLVMLITE_ENABLE_OPAQUE_POINTERS"] = "1"
import llvmlite.binding as llvm

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build" / "recording_tests"
OUT.mkdir(parents=True, exist_ok=True)
CLANG = os.environ.get("FPV_TEST_CLANG", "clang")
(OUT / "string.h").write_text(
    "#include <stddef.h>\nvoid *memcpy(void *, const void *, size_t);\n"
    "void *memset(void *, int, size_t);\nsize_t strlen(const char *);\n", encoding="utf-8")
llvm.initialize()
llvm.initialize_native_target()
llvm.initialize_native_asmprinter()
machine = llvm.Target.from_default_triple().create_target_machine()
libc = ct.CDLL("msvcrt")
for symbol in ("memcpy", "memset", "strlen"):
    llvm.add_symbol(symbol, ct.cast(getattr(libc, symbol), ct.c_void_p).value)
engines = []


def compile_c(stem, source=None):
    ir = OUT / (stem + ".ll")
    sp.run([str(CLANG), "--target=riscv64-unknown-elf", "-ffreestanding",
            "-O0", "-S", "-emit-llvm", "-I", str(OUT),
            str(source or ROOT / "main" / (stem + ".c")), "-o", str(ir)], check=True)
    text = ir.read_text()
    text = re.sub(r'target triple = ".*?"',
                  'target triple = "' + llvm.get_default_triple() + '"', text)
    text = re.sub(r'target datalayout = ".*?"',
                  'target datalayout = "' + str(machine.target_data) + '"', text)
    text = re.sub(r'"target-[^"]+"="[^"]*"', '', text)
    text = re.sub(r'"tune-cpu"="[^"]*"', '', text)
    # LLVM 19 annotations which do not affect these portable functions.
    text = re.sub(r'\bmemory\([^)]*\)', '', text)
    mod = llvm.parse_assembly(text)
    mod.verify()
    engine = llvm.create_mcjit_compiler(mod, machine)
    engine.finalize_object()
    engines.append(engine)
    return engine


def scaler_test():
    engine = compile_c("video_scale")
    scale = ct.CFUNCTYPE(ct.c_int, ct.c_void_p, ct.c_size_t, ct.c_uint32,
                        ct.c_uint32, ct.c_void_p, ct.c_size_t)(
                            engine.get_function_address("video_scale_2x_height"))
    # Two pixels per row, visibly different luma and U/V.
    src = ct.create_string_buffer(bytes([40, 1, 2, 200, 3, 4]))
    dst = ct.create_string_buffer(12)
    assert scale(src, 6, 2, 2, dst, 12) == 0
    assert dst.raw == bytes([40, 1, 2, 200, 1, 2,
                             40, 3, 4, 200, 3, 4])
    assert scale(src, 5, 2, 2, dst, 12) == -1
    assert scale(src, 6, 2, 2, dst, 11) == -1
    assert scale(src, 6, 3, 2, dst, 12) == -1
    # Entire 720x240 field: every output luma row must be an exact repeat.
    w, h = 720, 240
    row = w * 3 // 2
    data = bytearray(row * h)
    for y in range(h):
        for x in range(0, row, 3):
            data[y * row + x:y * row + x + 3] = bytes(
                [30 if y % 2 == 0 else 210, y, (x // 3) % 256])
    inp = ct.create_string_buffer(bytes(data))
    out = ct.create_string_buffer(len(data) * 2)
    assert scale(inp, len(data), w, h, out, len(data) * 2) == 0
    output = out.raw
    for y in range(h * 2):
        for x in range(0, row, 3):
            p = y * row + x
            assert output[p] == (30 if y % 2 == 0 else 210)
            assert output[p + 1] == y // 2
            assert output[p + 2] == (x // 3) % 256
    print("PASS: 720x240 -> 720x480, luma repeated, U/V parity preserved")


def uyvy_test():
    engine = compile_c("video_scale")
    scale = ct.CFUNCTYPE(ct.c_int, ct.c_void_p, ct.c_size_t, ct.c_uint32,
                        ct.c_uint32, ct.c_void_p, ct.c_size_t)(
                            engine.get_function_address("video_scale_2x_uyvy"))
    src = ct.create_string_buffer(bytes([40, 1, 2, 200, 3, 4]))
    dst = ct.create_string_buffer(16)
    assert scale(src, 6, 2, 2, dst, 16) == 0
    assert dst.raw == bytes([40, 1, 200, 2] * 2 + [40, 3, 200, 4] * 2)
    assert scale(src, 5, 2, 2, dst, 16) == -1
    assert scale(src, 6, 2, 2, dst, 15) == -1
    assert scale(src, 6, 3, 2, dst, 16) == -1
    w, h = 720, 240
    data = bytes([40, 20, 220] * (w // 2) + [200, 30, 230] * (w // 2)) * (h // 2)
    src = ct.create_string_buffer(data)
    dst = ct.create_string_buffer(w * h * 4)
    assert scale(src, len(data), w, h, dst, len(dst)) == 0
    rows = [bytes([40, 20, 200, 220] * (w // 2))] * 2
    rows += [bytes([40, 30, 200, 230] * (w // 2))] * 2
    assert dst.raw == b"".join(rows) * (h // 2)
    print("PASS: full 720x480 UYVY conversion, repeated luma and correct U/V")


def mjpeg_test():
    engine = compile_c("mjpeg_mux")
    writer_type = ct.CFUNCTYPE(ct.c_int, ct.c_void_p, ct.c_void_p, ct.c_size_t)
    patch_type = ct.CFUNCTYPE(ct.c_int, ct.c_void_p, ct.c_size_t, ct.c_void_p, ct.c_size_t)
    init = ct.CFUNCTYPE(ct.c_int, ct.c_void_p, writer_type, patch_type, ct.c_void_p,
                       ct.c_uint32, ct.c_uint32, ct.c_uint32)(engine.get_function_address("mjpeg_mux_init"))
    write = ct.CFUNCTYPE(ct.c_int, ct.c_void_p, ct.c_void_p, ct.c_size_t,
                        ct.c_int64)(engine.get_function_address("mjpeg_mux_write_frame"))
    finish = ct.CFUNCTYPE(ct.c_int, ct.c_void_p)(engine.get_function_address("mjpeg_mux_finish"))
    jpeg = sp.check_output(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                           "-i", "testsrc2=size=720x480", "-frames:v", "1", "-c:v", "mjpeg",
                           "-pix_fmt", "yuvj422p", "-f", "image2pipe", "-"])
    buf = ct.create_string_buffer(jpeg)
    content = bytearray()

    @writer_type
    def sink(ctx, ptr, n):
        content.extend(ct.string_at(ptr, n))
        return 0

    @patch_type
    def patch(ctx, offset, ptr, n):
        assert offset + n <= len(content)
        content[offset:offset + n] = ct.string_at(ptr, n)
        return 0

    @writer_type
    def fail(ctx, ptr, n):
        return -1

    @patch_type
    def fail_patch(ctx, offset, ptr, n):
        return -1

    mux = ct.create_string_buffer(256)
    assert init(mux, sink, patch, None, 720, 480, 60) == 0
    stamps = [5_000_000, 5_016_667, 7_500_000, 75_000_000, 75_016_667]
    for stamp in stamps:
        assert write(mux, buf, len(jpeg), stamp) == 0
    assert write(mux, buf, len(jpeg), stamp) == -1
    assert write(mux, buf, len(jpeg) - 2, stamp + 1000) == -1
    unfinished = OUT / "mjpeg_unfinished.mkv"
    unfinished.write_bytes(content)
    sp.run(["ffmpeg", "-v", "error", "-xerror", "-i", str(unfinished),
            "-f", "null", "-"], check=True)
    assert finish(mux) == 0
    assert finish(mux) == -1
    assert write(mux, buf, len(jpeg), stamp + 1000) == -1
    mkv = OUT / "mjpeg_timestamps.mkv"
    mkv.write_bytes(content)
    probe = json.loads(sp.check_output(["ffprobe", "-v", "error", "-show_frames",
        "-show_streams", "-show_format", "-of", "json", str(mkv)]))
    assert probe["streams"][0]["codec_name"] == "mjpeg"
    assert len(probe["frames"]) == len(stamps)
    for frame, stamp in zip(probe["frames"], stamps):
        assert (frame["width"], frame["height"], frame["key_frame"]) == (720, 480, 1)
        assert abs(float(frame["pts_time"]) - (stamp - stamps[0]) // 1000 / 1000) < 1e-6
    expected_duration = (stamps[-1] - stamps[0]) / 1e6 + 1 / 60
    assert abs(float(probe["format"]["duration"]) - expected_duration) < 1e-5
    sp.run(["ffmpeg", "-v", "error", "-xerror", "-i", str(mkv), "-f", "null", "-"], check=True)
    content.clear()
    assert init(mux, sink, fail_patch, None, 720, 480, 60) == 0
    assert write(mux, buf, len(jpeg), stamps[0]) == 0
    assert finish(mux) == -1
    assert init(mux, fail, patch, None, 720, 480, 60) == -1
    assert init(mux, sink, patch, None, 0, 480, 60) == -1
    print("PASS: MJPEG Matroska decoded, independent frames, real PTS (including 67.5s gap), duration and I/O errors")


def annexb_units(data):
    starts = list(re.finditer(b"\x00\x00(?:\x00)?\x01", data))
    return [(data[m.end()] & 31, m.start()) for m in starts]


def recording_names_test():
    engine = compile_c("recording_name")
    parse = ct.CFUNCTYPE(ct.c_int, ct.c_char_p)(
        engine.get_function_address("recording_index_from_name"))
    for name, expected in [(b"rec0000.ts", 0), (b"REC0001.TS", 1), (b"REC0007.MKV", 7),
                           (b"rec0042.h264", 42), (b"rec9999.mp4", 9999),
                           (b"rec0007.avi", 7)]:
        assert parse(name) == expected
    for name in [None, b"", b"r", b"rec", b"rec0000", b"rec0000.",
                 b"rec00000.ts", b"rec00x1.ts", b"other.ts", b"rec-001.ts"]:
        assert parse(name) == -1
    print("PASS: recording indices, legacy extensions, FAT case, malformed names")


def mux_test():
    engine = compile_c("ts_mux")
    writer_type = ct.CFUNCTYPE(ct.c_int, ct.c_void_p, ct.c_void_p, ct.c_size_t)
    init = ct.CFUNCTYPE(None, ct.c_void_p, writer_type, ct.c_void_p)(
        engine.get_function_address("ts_mux_init"))
    write = ct.CFUNCTYPE(ct.c_int, ct.c_void_p, ct.c_void_p, ct.c_size_t,
                        ct.c_int64)(engine.get_function_address("ts_mux_write_frame"))
    raw = OUT / "source.h264"
    sp.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
            "-f", "lavfi", "-i", "testsrc2=size=720x480:rate=60",
            "-frames:v", "60", "-c:v", "libx264", "-preset", "ultrafast",
            "-tune", "zerolatency", "-bf", "0", "-x264-params",
            "aud=1:repeat-headers=1:keyint=30", "-f", "h264", str(raw)], check=True)
    data = raw.read_bytes()
    starts = [p for kind, p in annexb_units(data) if kind == 9] + [len(data)]
    assert len(starts) == 61
    packets = bytearray()

    @writer_type
    def sink(ctx, ptr, length):
        packets.extend(ct.string_at(ptr, length))
        return 0

    mux = ct.create_string_buffer(128)
    init(mux, sink, None)
    timestamps = []
    capture = 5_000_000
    for i in range(60):
        frame = data[starts[i]:starts[i + 1]]
        # Alternate existing AUD and synthesized AUD; test both paths.
        if i % 2:
            nals = annexb_units(frame)
            frame = frame[nals[1][1]:]
        buf = ct.create_string_buffer(frame)
        if i:
            capture += 16_667 if i not in (15, 40) else 250_000
        timestamps.append(capture)
        assert write(mux, buf, len(frame), capture) == 0
    assert write(mux, buf, len(frame), capture) == -1  # duplicate PTS
    assert len(packets) % 188 == 0
    counters = {}
    for off in range(0, len(packets), 188):
        packet = packets[off:off + 188]
        assert packet[0] == 0x47
        pid = ((packet[1] & 31) << 8) | packet[2]
        cc = packet[3] & 15
        if pid in counters:
            assert cc == (counters[pid] + 1) % 16
        counters[pid] = cc
    ts = OUT / "timestamps.ts"
    ts.write_bytes(packets)
    probe = json.loads(sp.check_output([
        "ffprobe", "-v", "error", "-select_streams", "v:0", "-show_frames",
        "-show_entries", "frame=width,height,best_effort_timestamp_time",
        "-of", "json", str(ts)]))
    frames = probe["frames"]
    assert len(frames) == len(timestamps)
    for f, stamp in zip(frames, timestamps):
        assert (f["width"], f["height"]) == (720, 480)
        expected = (stamp - timestamps[0]) * 9 // 100 / 90_000 + 0.1
        assert abs(float(f["best_effort_timestamp_time"]) - expected) < 0.000012
    sp.run(["ffmpeg", "-v", "error", "-xerror", "-i", str(ts),
            "-f", "null", "-"], check=True)

    @writer_type
    def fail(ctx, ptr, length):
        return -1

    init(mux, fail, None)
    assert write(mux, buf, len(frame), capture) == -1
    print("PASS: FFmpeg decodes 60 frames; actual capture PTS retain two 250ms gaps")
    print("PASS: continuity counters, duplicate timestamp rejection, writer failure")


def rgb444_test():
    engine = compile_c("video_scale")
    scale = ct.CFUNCTYPE(ct.c_int, ct.c_void_p, ct.c_size_t, ct.c_uint32,
                        ct.c_uint32, ct.c_void_p, ct.c_size_t)(
                            engine.get_function_address("video_scale_2x_rgb565"))
    # Wire order is R0 G0 B0 R1 G1 B1. Check both sides of the shared byte.
    src = ct.create_string_buffer(bytes.fromhex("f0 00 f0 00 ff ff"))
    dst = ct.create_string_buffer(16)
    assert scale(src, 6, 2, 2, dst, 16) == 0
    assert dst.raw == bytes.fromhex("00 f8 e0 07") * 2 + bytes.fromhex("1f 00 ff ff") * 2
    assert scale(src, 5, 2, 2, dst, 16) == -1
    assert scale(src, 6, 2, 2, dst, 15) == -1
    assert scale(src, 6, 3, 2, dst, 16) == -1
    print("PASS: packed RGB444 to little-endian RGB565 with row repetition")

    to_yuv = ct.CFUNCTYPE(ct.c_int, ct.c_void_p, ct.c_size_t, ct.c_uint32,
                           ct.c_uint32, ct.c_void_p, ct.c_size_t)(
                               engine.get_function_address("video_scale_2x_rgb444_yuv420"))
    yuv = ct.create_string_buffer(12)
    assert to_yuv(src, 6, 2, 2, yuv, 12) == 0
    assert yuv.raw == bytes([72, 82, 144, 137, 82, 144,
                             184, 41, 235, 119, 41, 235])
    assert to_yuv(src, 5, 2, 2, yuv, 12) == -1
    assert to_yuv(src, 6, 2, 2, yuv, 11) == -1
    print("PASS: packed RGB444 to native H.264 input with repeated luma")


if __name__ == "__main__":
    scaler_test()
    uyvy_test()
    rgb444_test()
    recording_names_test()
    mux_test()
    mjpeg_test()
