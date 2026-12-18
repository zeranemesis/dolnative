"""Native zone identification tests with synthetic disc metadata."""
import hashlib
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import zone_audit as zones


class Zones(unittest.TestCase):
    def test_melee_external_alias_and_missing_descriptor(self):
        image = bytearray(0xC000)
        for offset, value in ((0, 256), (72, 0x803DF000), (144, len(image) - 256)):
            struct.pack_into(">I", image, offset, value)

        def put(address, value):
            struct.pack_into(">I", image, 256 + address - 0x803DF000, value)

        for i, index in enumerate([0, 1, 12, 16, 2, 4, 26, 12]):
            put(0x803E9960 + i * 12, index)
            if index in (0, 26):
                continue
            descriptor = 0x803E0100 + 32 * index
            put(0x803DFEDC + index * 4, descriptor)
            put(descriptor, index)
            put(descriptor + 8, descriptor + 12)
            name = f"/Gr{index}.dat\0".encode()
            start = 256 + descriptor + 12 - 0x803DF000
            image[start:start + len(name)] = name
        put(0x803E9960 + 26 * 12, 12)
        table = zones.melee_stages(image)
        self.assertEqual(table[2], "Gr12")
        self.assertEqual(table[2], table[7])
        self.assertNotIn(6, table)
        self.assertNotIn(26, table)
        put(0x803DFEDC + 12 * 4, 0)
        with self.assertRaises(ValueError):
            zones.melee_stages(image)
        with self.assertRaises(ValueError):
            zones.melee_stages(bytes(1024))


    def test_table_resolves_by_address_not_alphabetical_order(self):
        image = bytearray(2304)
        for offset, value in ((0, 256), (72, 0x80000000), (144, 2048)):
            struct.pack_into(">I", image, offset, value)
        for index, name, offset in ((86, "selmenuDll", 256), (10, "m402DLL", 300), (9, "m401Dll", 360)):
            data = f"dll/{name}.rel\0".encode()
            image[offset:offset+len(data)] = data
            struct.pack_into(">I", image, 512+8*index, 0x80000000+offset-256)
        self.assertEqual(zones.party_overlays(image, "GMPE01"),
                         {9: "m401dll", 10: "m402dll", 86: "selmenudll"})
        image[256] = 0
        with self.assertRaises(ValueError):
            zones.party_overlays(image, "GMPE01")

    def test_zero_offset_in_code_section_is_valid(self):
        header = bytearray(64)
        struct.pack_into(">I", header, 12, 3)
        self.assertFalse(zones.active_rel(header))
        header[48] = 1
        self.assertTrue(zones.active_rel(header))
        header[48] = 3
        self.assertFalse(zones.active_rel(header))

    def test_maps_do_not_count_movies(self):
        self.assertIsNone(zones.resource_group("GM4P01", "files/Movie/play1_50.thp"))
        for path in ("BabyLuigi.arc", "BabyLuigiL.arc"):
            self.assertEqual(zones.resource_group("GM4P01", "files/Course/"+path), "babyluigi")
        self.assertEqual(zones.resource_group("GZ2P01", "files/res/Stage/D_MN01/R03_00.arc"), "d_mn01/r03_00")

    def test_only_real_reads_after_request_are_counted(self):
        files = {"files/GrNBa.dat": (0x1234, 1024)}
        read = "dvd: read disc 00001234 + 20, 40 bytes -> 804C2AC0"
        event = "melee warp: mode 6 state 4 stage 31"
        log = [read, event, "dvd: /GrNBa.dat -> 405", read, read, event,
               read.replace("+ 20", "+ 400"), read.replace("40 bytes", "0 bytes")]
        self.assertEqual(list(zones.zone_reads(files, log)), [(event, "files/GrNBa.dat")])

    def test_sweep_requires_link_and_progress_each_time(self):
        plan = [(46, "m532dll"), (47, "m533dll")]
        first = ["MP4 warp overlay 112 -> 46", "REL m532Dll linked at 0x80492400",
                 "perf: 50", "perf: 51", "MP4 sweep return -> 112 (next 47)"]
        second = ["MP4 warp overlay 112 -> 47", "REL m533dll linked at 0x80492400",
                  "perf: 51", "perf: 50"]
        self.assertEqual(list(zones.sweep_errors(first+second, plan)), [])
        for log in (first, first+second[:-1], first+second[:1]+second[2:], second+first):
            self.assertTrue(list(zones.sweep_errors(log, plan)))
        log = first+["HuMem>memory free error. 80c16920"]+second+["HuMem>memory alloc error"]
        errors = list(zones.sweep_errors(log, plan))
        self.assertEqual(len(errors), 2)
        self.assertIn("46 exit", errors[0])
        self.assertIn("47 run", errors[1])
        natural = first[:-1]+["objman>Ovl Return 1=0(1)", "HuMem>memory free error.",
                             "REL bootDll linked at 0x80492400", first[-1]]+second
        self.assertEqual(list(zones.sweep_errors(natural, plan)), ["46 exit: HuMem>memory free error."])

    def test_hashes_include_entire_file_and_reject_truncation(self):
        with tempfile.TemporaryDirectory() as tmp:
            image = Path(tmp) / "test.iso"
            data = b"x"*1048576+b"abc"
            image.write_bytes(b"GM4P01"+data)
            with patch.object(zones.disc, "list_files", return_value={"files/Course/Daisy.arc": (6, len(data))}):
                self.assertEqual(list(zones.audit(image))[0][3], hashlib.sha256(data).hexdigest())
                image.write_bytes(b"GM4P01"+data[:-1])
                with self.assertRaises(ValueError):
                    list(zones.audit(image))


if __name__ == "__main__":
    unittest.main()
