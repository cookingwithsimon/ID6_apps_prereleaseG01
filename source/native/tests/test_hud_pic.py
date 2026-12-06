"""Run hud-pic on the host three ways. No car needed.

1. The preview build: the lettered grid and a picture file come out as drawn.
2. Against a loopback stand-in cluster (SOME/IP 0xB006): the junction-view frames, the picture
   position, the refresh every 0.3 s and the factory clear at the end.
3. The car backend itself against a stand-in libscreen and layer manager tool: the window is set
   up in BMW's order and the layer manager gets the commands that worked on Simon's car."""
import os
import socket
import stat
import struct
import subprocess
import tempfile
import threading
import unittest
from pathlib import Path

BUILD = Path(__file__).resolve().parents[1] / "build"
PREVIEW = str(BUILD / "hud-pic")
CAR = str(BUILD / "hud-pic-fake-car")
REOPEN = str(BUILD / "test-hudpic-reopen")
LAYER = "2197815296"            # 0x83000000
# what was typed on the car on 2026-12-06, in order
SHOW = [f"create layer {LAYER} 800 480", f"set layer {LAYER} render order 1025",
        "set surface 1025 source region 0 0 800 480", "set surface 1025 destination region 0 0 800 480",
        "set surface 1025 visibility 1", f"set layer {LAYER} visibility 1", f"set screen 1 render order {LAYER}"]
SHOW_ONCE = ["--no-ric", "--seconds", "0"]
HIDE = [f"set layer {LAYER} visibility 0", "set surface 1025 visibility 0", f"destroy layer {LAYER}"]
CLEAR_FIRST = bytes.fromhex("000000c821000000210000002a0000000221000000210f000000ffffffff07")
# a stand-in LayerManagerControl: notes its words and answers the two questions hudpic asks
TOOL = """#!/bin/sh
echo "$*" >> "$FAKE_LMC_LOG"
echo "$LD_LIBRARY_PATH" > "$FAKE_LMC_LOG.libs"
case "$*" in
"get screen 1") grep -q "^set screen 1 render order" "$FAKE_LMC_LOG" && echo "- layer render order:   2197815296(0x83000000), ";;
"get surface 1025") echo "- native surface:     1571144";;
esac
"""


def exact(conn, n):
    out = b""
    while len(out) < n:
        data = conn.recv(n - len(out))
        if not data:
            raise EOFError
        out += data
    return out


def cluster(srv, frames, refuse_method=None):
    try:
        conn, _ = srv.accept()
    except OSError:
        return
    conn.sendall(struct.pack(">HHIHHBBBB", 0xFFFF, 0x8000, 8, 0xDEAD, 0xBEEF, 1, 1, 2, 0))       # magic cookie
    try:
        while True:
            svc, method, length, client, session, _, _, mtype, _ = struct.unpack(">HHIHHBBBB", exact(conn, 16))
            body = exact(conn, length - 8)
            frames.append((svc, method, client, mtype, body))
            conn.sendall(struct.pack(">HHIHHBBBB", 0xB006, 0x8001, 12, 0, 0, 1, 1, 2, 0) + b"\1\2\3\4")   # an event first
            refused = method == refuse_method and [f[1] for f in frames].count(method) == 1
            conn.sendall(struct.pack(">HHIHHBBBB", svc, method, 8, client, session, 1, 1,
                                     0x81 if refused else 0x80, 0x28 if refused else 0))
    except (EOFError, ConnectionError):
        pass
    finally:
        conn.close()


def with_cluster(args, refuse_method=None):
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)
    frames = []
    thread = threading.Thread(target=cluster, args=(srv, frames, refuse_method), daemon=True)
    thread.start()
    with tempfile.TemporaryDirectory() as tmp:
        run = subprocess.run([PREVIEW, "--kombi", "127.0.0.1:%d" % srv.getsockname()[1]] + args, capture_output=True,
                             text=True, timeout=30, env=dict(os.environ, HUDPIC_OUT=tmp + "/out.bmp"))
    thread.join(5)
    srv.close()
    return run, frames


def read_bmp(path):
    data = Path(path).read_bytes()
    offset, width, height, bits = struct.unpack_from("<I", data, 10)[0], *struct.unpack_from("<ii", data, 18), data[28]
    assert (width, height, bits) == (800, 480, 32)

    def pixel(x, y):
        b, g, r, a = data[offset + ((height - 1 - y) * width + x) * 4:][:4]
        return r, g, b, a
    return pixel


class Preview(unittest.TestCase):
    def test_grid(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = tmp + "/grid.bmp"
            run = subprocess.run([PREVIEW, "--no-ric", "--seconds", "0"], capture_output=True, text=True,
                                 env=dict(os.environ, HUDPIC_OUT=out))
            self.assertEqual(run.returncode, 0, run.stderr)
            pixel = read_bmp(out)
        self.assertEqual(pixel(10, 10), (210, 0, 0, 255))            # A1 red
        self.assertEqual(pixel(110, 10), (0, 160, 0, 255))           # B1 green
        self.assertEqual(pixel(210, 10), (0, 0, 220, 255))           # C1 blue
        self.assertEqual(pixel(310, 10), (70, 70, 70, 255))
        self.assertEqual(pixel(410, 10), (25, 25, 25, 255))
        for edge in ((0, 0), (799, 0), (0, 479), (799, 479), (400, 3), (3, 240), (796, 240), (400, 476)):
            self.assertEqual(pixel(*edge), (255, 255, 255, 255), edge)
        # every cell carries white letters on its own background
        for col in range(8):
            for row in range(5):
                box = {pixel(col * 100 + x, row * 96 + y) for x in range(17, 83) for y in range(27, 69)}
                self.assertEqual(len(box), 2, (col, row))
                self.assertIn((255, 255, 255, 255), box)

    def test_picture_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            rows = b"".join(bytes([x & 255, y & 255, 7]) * 1 for y in range(480) for x in range(800))   # B, G, R
            head = b"BM" + struct.pack("<IHHIIiiHHIIiiII", 54 + len(rows), 0, 0, 54, 40, 800, 480, 1, 24, 0, len(rows), 0, 0, 0, 0)
            Path(tmp + "/in.bmp").write_bytes(head + rows)
            run = subprocess.run([PREVIEW, "--no-ric", "--seconds", "0", "--bmp", tmp + "/in.bmp"], capture_output=True,
                                 text=True, env=dict(os.environ, HUDPIC_OUT=tmp + "/out.bmp"))
            self.assertEqual(run.returncode, 0, run.stderr)
            pixel = read_bmp(tmp + "/out.bmp")
            self.assertEqual(pixel(5, 479), (7, 0, 5, 255))          # the file's first row is the bottom one
            self.assertEqual(pixel(300, 0), (7, 479 & 255, 300 & 255, 255))
            Path(tmp + "/small.bmp").write_bytes(head[:18] + struct.pack("<ii", 400, 240) + head[26:] + rows)
            run = subprocess.run([PREVIEW, "--no-ric", "--seconds", "0", "--bmp", tmp + "/small.bmp"], capture_output=True,
                                 text=True, env=dict(os.environ, HUDPIC_OUT=tmp + "/out.bmp"))
            self.assertEqual(run.returncode, 1)
            self.assertIn("800 x 480", run.stderr)


class Cluster(unittest.TestCase):
    def assert_cleared(self, frames):
        """The last six frames are the factory's own clear."""
        self.assertEqual([f[1] for f in frames[-6:]], [0x0009, 0x0009, 0x0009, 0x000C, 0x0004, 0x0009])
        self.assertEqual(frames[-6][4][:31], CLEAR_FIRST)

    def test_window_frames(self):
        run, frames = with_cluster(["--seconds", "1", "--pos", "140,90"])
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertIn("cluster: window open, position 140,90", run.stdout)
        self.assertTrue(all(f[0] == 0xB006 and f[2] == 0x7E01 and f[3] == 0 and f[4][:4] == b"\0\0\0\xc8" for f in frames))
        pip = bytes.fromhex("000000c8" "02000000" "02" "0000000b" "00000003" "02000000" "02" "0320" "01e0" "00" "01")
        pips = [i for i, f in enumerate(frames) if f[1] == 0x0003 and f[4] == pip]
        position = bytes.fromhex("000000c8" "1e000000" "1e" "0000000f" "00000004" "1e000000" "1e" "008c" "005a" "ffffffff" "0000")
        positions = [i for i, f in enumerate(frames) if f[1] == 0x0009 and f[4] == position]
        self.assertGreaterEqual(len(pips), 3)                        # shown once, then every 0.3 s
        self.assertLessEqual(len(pips), 6)
        self.assertEqual(len(positions), len(pips))
        self.assertTrue(all(frames[i - 1][1] == 0x0002 for i in pips))         # asked for before each send
        sketch = next(f[4] for f in frames if f[1] == 0x000B and f[4][8] == 7 and b"\x02\x00\x00\x00" in f[4][17:])
        self.assertEqual(sketch[4:9], bytes.fromhex("0700000007"))
        label = [f[4] for f in frames if f[1] == 0x0003 and f[4][4:9] == bytes.fromhex("0300000003")][-1]
        self.assertEqual(struct.unpack(">I", label[9:13])[0], len(label) - 17)
        self.assertTrue(label.endswith(b"\xfe\xff" + "GRID".encode("utf-16-be") + b"\0\0"), label.hex())
        self.assert_cleared(frames)

    def test_refused_frame(self):
        run, frames = with_cluster(["--seconds", "5"], refuse_method=0x000B)
        self.assertEqual(run.returncode, 1)
        self.assertIn("refused a frame (type 0x81, code 0x28)", run.stderr)
        self.assert_cleared(frames)                                  # it still cleared up

    def test_no_cluster(self):
        run = subprocess.run([PREVIEW, "--kombi", "127.0.0.1:9", "--seconds", "1"], capture_output=True, text=True,
                             timeout=20, env=dict(os.environ, HUDPIC_OUT=os.devnull))
        self.assertEqual(run.returncode, 1)
        self.assertIn("no link", run.stderr)


class CarBackend(unittest.TestCase):
    def run_car(self, args, display="2", tool=TOOL, binary=CAR, **more):
        with tempfile.TemporaryDirectory() as tmp:
            Path(tmp + "/lmc").write_text(tool)
            os.chmod(tmp + "/lmc", os.stat(tmp + "/lmc").st_mode | stat.S_IXUSR)
            os.mkdir(tmp + "/screen")
            env = dict(os.environ, HUDPIC_TEST_LMC=tmp + "/lmc", HUDPIC_TEST_SCREEN=tmp + "/screen", FAKE_DISPLAY=display,
                       FAKE_LMC_LOG=tmp + "/lmc.log", FAKE_SCREEN_LOG=tmp + "/screen.log", FAKE_SCREEN_POST=tmp + "/post.raw",
                       HUDPIC_TEST_SHELL_OUT=tmp + "/shell.out", LD_LIBRARY_PATH="/somewhere", **more)
            run = subprocess.run([binary] + args, capture_output=True, text=True, timeout=60, env=env)
            read = lambda name: Path(tmp + "/" + name).read_text().splitlines() if os.path.exists(tmp + "/" + name) else []
            post = Path(tmp + "/post.raw").read_bytes() if os.path.exists(tmp + "/post.raw") else b""
            return run, read("lmc.log"), read("screen.log"), post, read("lmc.log.libs")

    def test_show_and_hide(self):
        run, lmc, screen, post, libs = self.run_car(SHOW_ONCE)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual([c for c in lmc if not c.startswith("get ")], SHOW + HIDE)
        self.assertEqual(libs, ["/opt/sys/lib:/fs/sda0/opt/sys/lib:/somewhere"])
        # BMW's order: size, buffer size, usage, position, format, id, buffers; then a post
        self.assertEqual(screen[:10], ["context 0", "window", "set 40 = 800", "set 5 = 800", "set 48 = 14", "set 35 = 0",
                                       "set 14 = 8", "set 20 = text 4 1025", "buffers 1", "post 1 rect 800480"])
        self.assertEqual(screen[-2:], ["destroy window", "destroy context"])
        self.assertIn("window 1025: display 2", run.stdout)
        # the posted picture is the grid, rows packed without the buffer's padding, as B G R A
        self.assertEqual(len(post), 800 * 480 * 4)
        self.assertEqual(post[(10 * 800 + 10) * 4:][:4], bytes([0, 0, 210, 255]))
        self.assertEqual(post[(10 * 800 + 210) * 4:][:4], bytes([220, 0, 0, 255]))
        self.assertEqual(post[(479 * 800 + 799) * 4:][:4], bytes([255, 255, 255, 255]))

    def test_tool_through_the_shell(self):
        """Where starting the tool directly fails, the same commands go through the shell."""
        run, lmc, _, _, libs = self.run_car(SHOW_ONCE, HUDPIC_TEST_NO_SPAWN="1")
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual([c for c in lmc if not c.startswith("get ")], SHOW + HIDE)
        self.assertEqual(libs, ["/opt/sys/lib:/fs/sda0/opt/sys/lib:/somewhere"])
        self.assertIn("- layer render order:   2197815296", run.stdout)
        self.assertIn("run through the shell", run.stdout)

    def test_wrong_display_is_not_shown(self):
        run, lmc, screen, _, _ = self.run_car(SHOW_ONCE, display="1")
        self.assertEqual(run.returncode, 1)
        self.assertIn("off the second display", run.stderr)
        self.assertEqual([c for c in lmc if not c.startswith("get ")], [])
        self.assertEqual(screen[-2:], ["destroy window", "destroy context"])

    def test_layer_not_taken(self):
        silent = TOOL.replace('"get screen 1")', '"get screen 9")')
        run, lmc, _, _, _ = self.run_car(SHOW_ONCE, tool=silent)
        self.assertEqual(run.returncode, 1)
        self.assertIn("did not take our layer", run.stderr)
        self.assertEqual([c for c in lmc if not c.startswith("get ")], SHOW + HIDE)

    def test_open_twice(self):
        run, lmc, screen, post, _ = self.run_car([], binary=REOPEN)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual([c for c in lmc if not c.startswith("get ")], (SHOW + HIDE) * 2)
        self.assertEqual(screen.count("window"), 2)
        self.assertEqual(screen.count("destroy window"), 2)
        self.assertEqual(post[:4], bytes([3, 2, 1, 255]))

    def test_undo(self):
        run, lmc, screen, _, _ = self.run_car(["--undo"])
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual(lmc, HIDE)
        self.assertEqual(screen, [])


if __name__ == "__main__":
    unittest.main()
