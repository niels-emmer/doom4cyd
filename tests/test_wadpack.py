"""Host tests for tools/wadpack (the DOOM1.WAD -> doom4cyd WAD image pipeline).

Pure Python, no board, no WAD file needed:
    python3 -m unittest discover -s tests
"""
import math
import os
import struct
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools", "wadpack"))

import wadpack as W  # noqa: E402


class AdpcmTest(unittest.TestCase):
    def test_roundtrip_is_close(self):
        # A swept tone: the decoder's output must track the encoder's input.
        samples = [max(-128, min(127, int(100 * math.sin(i * 0.07) + 25 * math.sin(i * 0.013))))
                   for i in range(900)]
        predictor, step_index, nibbles = W.adpcm_encode(samples)
        decoded = W.adpcm_decode(predictor, step_index, nibbles, len(samples))
        self.assertEqual(len(samples), len(decoded))
        errors = [abs(a - b) for a, b in zip(samples, decoded)]
        self.assertLess(max(errors), 64, "IMA ADPCM error bound (4 bits, peak amplitude 125)")
        self.assertLess(sum(errors) / len(errors), 8, "mean error")

    def test_roundtrip_silence_and_extremes(self):
        for samples in ([0] * 64, [127] * 32, [-128] * 32, [0, 127, -128, 127, -128, 0]):
            predictor, step_index, nibbles = W.adpcm_encode(samples)
            decoded = W.adpcm_decode(predictor, step_index, nibbles, len(samples))
            self.assertEqual(len(decoded), len(samples))
            if samples == [0] * 64:
                self.assertTrue(all(d == 0 for d in decoded))

    def test_decode_zeroes_unused_nibbles(self):
        predictor, step_index, nibbles = W.adpcm_encode([10, 20, 30])
        # 3 samples -> 2 nibbles -> 1 byte; decoding asked for 3 samples returns 3.
        decoded = W.adpcm_decode(predictor, step_index, nibbles, 3)
        self.assertEqual(len(decoded), 3)


class ResampleTest(unittest.TestCase):
    def test_length_and_endpoints(self):
        src = [0, 100, 0, -100]
        out = W.resample_linear(src, 13379, 11025)
        self.assertAlmostEqual(len(out), len(src) * 11025 / 13379, delta=1)
        self.assertEqual(out[0], 0)

    def test_same_rate_is_identity(self):
        self.assertEqual(W.resample_linear([1, 2, 3], 11025, 11025), [1, 2, 3])


class SfxEncodeTest(unittest.TestCase):
    def _gba_sfx(self, samples, rate=13379):
        blob = struct.pack("<HHI", W.SFX_GBAWADUTIL_PCM, rate, len(samples))
        return blob + bytes(s & 0xFF for s in samples)

    def test_encode_adpcm_header_and_decode(self):
        samples = [int(60 * math.sin(i * 0.2)) for i in range(200)]
        lump = W.encode_sfx("DSTEST", self._gba_sfx(samples), adpcm=True)
        fmt, rate, nsamples, predictor, step_index, _pad = struct.unpack_from("<HHIhBB", lump)
        self.assertEqual(fmt, W.SFX_DOOM4CYD_ADPCM)
        self.assertEqual(rate, W.SFX_RATE)
        self.assertEqual(nsamples, round(len(samples) * W.SFX_RATE / 13379))
        decoded = W.adpcm_decode(predictor, step_index, lump[12:], nsamples)
        self.assertEqual(len(decoded), nsamples)
        self.assertTrue(any(abs(d) > 10 for d in decoded), "decoded audio is not silence")

    def test_encode_pcm8(self):
        samples = [10, -10, 20]
        lump = W.encode_sfx("DSTEST", self._gba_sfx(samples, rate=W.SFX_RATE), adpcm=False)
        fmt, rate, nsamples = struct.unpack_from("<HHI", lump)
        self.assertEqual(fmt, W.SFX_DOOM4CYD_PCM8)
        self.assertEqual(rate, W.SFX_RATE)
        self.assertEqual(lump[8:], bytes(s & 0xFF for s in samples))

    def test_rejects_unknown_format(self):
        with self.assertRaises(ValueError):
            W.encode_sfx("DSBAD", struct.pack("<HHI", 9, 11025, 4) + b"\0" * 4, True)


class TransformTest(unittest.TestCase):
    def _wad(self):
        names = ["COLORMAP", "DEMO1", "DEMO2", "E1M1", "THINGS", "LINEDEFS", "SIDEDEFS", "SEGS",
                 "SSECTORS", "NODES", "SECTORS", "REJECT", "BLOCKMAP", "SECLINES", "E1M6", "THINGS",
                 "LINEDEFS", "SIDEDEFS", "SEGS", "SSECTORS", "NODES", "SECTORS", "REJECT",
                 "BLOCKMAP", "SECLINES", "D_E1M1", "D_E1M2", "WILV01", "WILV10", "WILV20",
                 "HELP2", "M_EPI2", "STYSNUM0", "DSTEST"]
        lumps = []
        for i, n in enumerate(names):
            if n == "DSTEST":
                data = struct.pack("<HHI", 3, 13379, 4) + bytes([0, 10, 20, 30])
            elif n.startswith("E1M") and n in ("E1M1", "E1M6"):
                data = b""
            elif n == "THINGS":
                data = b"x" * 100
            elif n.startswith("WILV") or n.startswith("HELP") or n.startswith("M_"):
                data = b"p" * 38400
            else:
                data = b"\x01" * 16
            lumps.append((n, data))
        return lumps

    def test_cuts(self):
        lumps = self._wad()
        out, report = W.transform(lumps, drop_maps={"E1M6"}, adpcm=False)
        names = [n for n, _ in out]
        data = dict(out)
        # demos removed
        self.assertNotIn("DEMO1", names)
        self.assertNotIn("DEMO2", names)
        # music kept as a zero-length name so S_ChangeMusic lookups stay harmless
        self.assertIn("D_E1M1", names)
        self.assertEqual(len(data["D_E1M1"]), 0)
        # shareware prune: episode 2/3 level cards gone, episode 1 kept, episode pictures kept
        self.assertNotIn("WILV10", names)
        self.assertNotIn("WILV20", names)
        self.assertIn("WILV01", names)
        self.assertIn("M_EPI2", names)
        # big screen stubbed to a small black patch
        self.assertEqual(data["HELP2"], W.black_patch())
        # whole map group E1M6 dropped, E1M1 intact
        self.assertIn("E1M1", names)
        self.assertNotIn("E1M6", names)
        self.assertEqual(names.count("THINGS"), 1)
        self.assertEqual(len([n for n in names if n == "LINEDEFS"]), 1)
        # SFX converted
        fmt = struct.unpack_from("<H", data["DSTEST"])[0]
        self.assertEqual(fmt, W.SFX_DOOM4CYD_PCM8)
        # bookkeeping: savings are reported as positive, dropped maps as negative
        self.assertGreater(report["demos"], 0)
        self.assertLess(report["dropped maps"], 0)
        self.assertGreater(report["stubbed screens"], 0)

    def test_drop_maps_rejects_unknown_names(self):
        with self.assertRaises(ValueError):
            W.transform(self._wad(), drop_maps={"E1M10"}, adpcm=True)
        with self.assertRaises(ValueError):
            W.transform(self._wad(), drop_maps={"MAP01"}, adpcm=True)

    def test_keep_music_option(self):
        out, _ = W.transform(self._wad(), drop_maps=set(), adpcm=True, keep_music=True)
        self.assertGreater(len(dict(out)["D_E1M1"]), 0)

    def test_wad_roundtrip(self):
        lumps = [("A", b"1234"), ("B", b"x"), ("C", b"")]
        path = os.path.join(ROOT, "tests", "_tmp_roundtrip.wad")
        try:
            W.write_wad(path, b"IWAD", lumps)
            ident, back = W.read_wad(path)
            self.assertEqual(ident, b"IWAD")
            self.assertEqual(back, lumps)
        finally:
            if os.path.exists(path):
                os.unlink(path)


class WadImageTest(unittest.TestCase):
    """Checks the real packed image when it has been built (CI builds it first)."""

    image = os.path.join(ROOT, "firmware", "build", "wad.bin")

    def setUp(self):
        if not os.path.exists(self.image):
            self.skipTest("firmware/build/wad.bin not built")

    def test_fits_partition_and_has_expected_lumps(self):
        ident, lumps = W.read_wad(self.image)
        self.assertEqual(ident, b"IWAD")
        size = W.wad_total(lumps)
        self.assertLessEqual(size, W.DEFAULT_MAX_BYTES)
        names = {n for n, _ in lumps}
        for i in range(1, 10):
            self.assertIn(f"E1M{i}", names, "all nine E1 maps are present")
        for needed in ("TITLEPIC", "GBAPAL", "GBASTATE", "GBAMOBJ"):
            self.assertIn(needed, names)
        self.assertIn("M_EPI2", names, "episode menu pictures stay: shareware menu draws them")
        self.assertNotIn("DEMO1", names)
        self.assertNotIn("GUSBANK", names, "no music instruments in the image")
        ds = [(n, d) for n, d in lumps if n.startswith("DS")]
        self.assertGreater(len(ds), 40)
        for n, d in ds:
            fmt = struct.unpack_from("<H", d)[0]
            self.assertEqual(fmt, W.SFX_DOOM4CYD_ADPCM, f"{n} is ADPCM")
            self.assertEqual(struct.unpack_from("<H", d, 2)[0], W.SFX_RATE, f"{n} rate")
        # every level-name card for episode 1 is present, episode 2/3 are pruned
        self.assertIn("WILV01", names)
        self.assertNotIn("WILV11", names)


if __name__ == "__main__":
    unittest.main()
