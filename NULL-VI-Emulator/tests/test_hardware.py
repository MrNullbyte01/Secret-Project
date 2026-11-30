import unittest

from hardware import is_supported_rtx_family, parse_nvidia_smi_csv


class NvidiaParserTests(unittest.TestCase):
    def test_parses_3050_ti(self):
        info = parse_nvidia_smi_csv(
            "NVIDIA GeForce RTX 3050 Ti Laptop GPU, 566.07, 4096, 1024, 37, 62"
        )
        self.assertIsNotNone(info)
        assert info is not None
        self.assertEqual(info.name, "NVIDIA GeForce RTX 3050 Ti Laptop GPU")
        self.assertEqual(info.memory_total_mb, 4096)
        self.assertEqual(info.memory_used_mb, 1024)
        self.assertEqual(info.utilization_percent, 37)
        self.assertEqual(info.temperature_c, 62)
        self.assertAlmostEqual(info.memory_total_gb or 0, 4.0)

    def test_handles_na_sensor(self):
        info = parse_nvidia_smi_csv(
            "NVIDIA GeForce RTX 3050 Ti, 566.07, 4096, 512, N/A, N/A"
        )
        self.assertIsNotNone(info)
        assert info is not None
        self.assertIsNone(info.utilization_percent)
        self.assertIsNone(info.temperature_c)

    def test_rejects_empty_or_malformed_rows(self):
        self.assertIsNone(parse_nvidia_smi_csv(""))
        self.assertIsNone(parse_nvidia_smi_csv("GPU, 566.07"))


class GpuFamilyTests(unittest.TestCase):
    def test_rtx_3050_ti_matches_documented_family(self):
        self.assertTrue(is_supported_rtx_family("NVIDIA GeForce RTX 3050 Ti Laptop GPU"))

    def test_non_rtx_does_not_match(self):
        self.assertFalse(is_supported_rtx_family("NVIDIA GeForce GTX 1650"))
        self.assertFalse(is_supported_rtx_family("AMD Radeon RX 9070 XT"))


if __name__ == "__main__":
    unittest.main()
