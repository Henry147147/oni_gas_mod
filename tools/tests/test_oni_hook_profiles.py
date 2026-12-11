"""Native hook profiles reject drift instead of selecting approximate addresses."""
import copy
import json
from pathlib import Path
import re
import sys
import struct
import unittest
import unittest.mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import oni_hook_profiles as profiles


class NativeProfileTests(unittest.TestCase):
    def setUp(self):
        self.value = json.loads(profiles.PROFILE.read_text())
        # Profiles accumulate per platform (Windows first); index the first
        # image of each platform and the Linux one that owns trampolines.
        platforms = [p["platform"] for p in self.value["profiles"]]
        self.windows, self.linux = platforms.index("windows-x64"), platforms.index("linux-x64")

    def test_pinned_profiles_and_platform_specific_step(self):
        profiles.validate(self.value)
        win, linux = self.value["profiles"][self.windows], self.value["profiles"][self.linux]
        self.assertEqual(len(win["hooks"]), 25)
        self.assertEqual(len(linux["hooks"]), 29)
        a,b=(next(h for h in p['hooks'] if h['role']=='chunk-heat') for p in (win,linux))
        self.assertNotEqual(a['signature'],b['signature'])
        self.assertEqual(a['native_layout'],b['native_layout'])
        self.assertNotIn("emitter-dispatch", [h["role"] for h in win["hooks"]])
        self.assertEqual(next(h["signature"] for h in linux["hooks"] if h["role"] == "gas-displacement"), "float(uint16,int,int,int,data*)")
        self.assertNotIn("gas-interaction", [h["role"] for h in win["hooks"]])
        self.assertEqual(next(h["signature"] for h in linux["hooks"] if h["role"] == "gas-interaction"), "bool(data*,events*,int)")
        self.assertNotIn("step", [h["role"] for h in win["hooks"]])
        self.assertNotEqual(win["assembly_sha256"], linux["assembly_sha256"])
        self.assertNotEqual(win["native_sha256"], linux["native_sha256"])

    def test_missing_duplicate_or_misidentified_hooks_rejected(self):
        for mutate in (lambda p: p["hooks"].pop(),
                       lambda p: p["hooks"].append(p["hooks"][0]),
                       lambda p: p["hooks"][0].update(role="other"),
                       lambda p: p["hooks"][0].update(signature="int()"),
                       lambda p: p["hooks"][0].update(symbol="unknown")):
            for index in range(len(self.value["profiles"])):
                value = copy.deepcopy(self.value)
                mutate(value["profiles"][index])
                with self.assertRaises(ValueError): profiles.validate(value)

    def test_unknown_build_abi_or_fingerprint_rejected(self):
        for key in ("oni_build", "schema_version"):
            value = copy.deepcopy(self.value); value[key] += 1
            with self.assertRaises(ValueError): profiles.validate(value)
        for update in ({"rva": 0}, {"fingerprint_bytes": 8}, {"fingerprint_sha256": "0" * 63}):
            for index in range(len(self.value["profiles"])):
                value = copy.deepcopy(self.value); value["profiles"][index]["hooks"][0].update(update)
                with self.assertRaises(ValueError): profiles.validate(value)
        value = copy.deepcopy(self.value); value["profiles"][-1]["oni_build"] = 744824
        with self.assertRaises(ValueError): profiles.validate(value)

    def test_codegen_contains_hashes_without_game_code(self):
        text = profiles.header(self.value)
        for value in self.value["profiles"]:
            # The backend selects a profile by normalised identity; whole-file
            # and managed-assembly hashes are no longer compiled in.
            self.assertIn(value["native_identity"], text)
            self.assertNotIn(value["native_sha256"], text)
            self.assertNotIn(value["assembly_sha256"], text)
        self.assertNotIn("0x48,", text)

    def test_publication_bindings_preserve_observer_abi_and_reject_drift(self):
        for platform in range(len(self.value["profiles"])):
            bindings=self.value['profiles'][platform]['publication_bindings']
            self.assertEqual([h['role'] for h in bindings],['copy-to-game','prepare-game-data-update'])
            for update in ({'rva':0},{'signature':'void()'},{'symbol':'other'},{'fingerprint_sha256':'bad'},
                           {'rva':self.value['profiles'][platform]['hooks'][0]['rva']}):
                value=copy.deepcopy(self.value);value['profiles'][platform]['publication_bindings'][0].update(update)
                with self.assertRaises(ValueError):profiles.validate(value)
            value=copy.deepcopy(self.value);value['profiles'][platform]['publication_bindings'].pop()
            with self.assertRaises(ValueError):profiles.validate(value)
        legacy=copy.deepcopy(self.value)
        for platform in legacy['profiles']:del platform['publication_bindings']
        profiles.validate(legacy)
        self.assertIn('std::array<HookProfile, 0> profile_0_bindings',profiles.header(legacy))
        self.assertIn('std::array<HookProfile, 2> profile_0_bindings',profiles.header(self.value))

    def test_native_body_layout_and_private_location_drift_rejected(self):
        for platform in range(len(self.value["profiles"])):
            for key in profiles.CHUNK_HEAT_LAYOUT:
                value=copy.deepcopy(self.value)
                next(h for h in value['profiles'][platform]['hooks'] if h['role']=='chunk-heat')['native_layout'][key]+=4
                with self.assertRaises(ValueError):profiles.validate(value)
            value=copy.deepcopy(self.value)
            next(h for h in value['profiles'][platform]['hooks'] if h['role']=='chunk-heat')['rva']+=16
            with self.assertRaises(ValueError):profiles.validate(value)

    def test_private_locations_are_registered_per_inspected_image(self):
        # Each platform may hold several inspected images, each with its own
        # whole-file SHA-256; a profile for any other image is refused.
        for platform, locations in profiles.CHUNK_HEAT_LOCATIONS.items():
            self.assertIsInstance(locations, dict)
            self.assertTrue(locations and all(re.fullmatch("[0-9a-f]{64}", key) and value > 0 for key, value in locations.items()))
        for profile in self.value["profiles"]:
            hook = next(h for h in profile["hooks"] if h["role"] == "chunk-heat")
            self.assertEqual(profiles.CHUNK_HEAT_LOCATIONS[profile["platform"]][profile["native_sha256"]], hook["rva"])
        extra = copy.deepcopy(self.value["profiles"][self.windows])
        extra.update(native_identity="e" * 64, native_sha256="e" * 64, oni_build=744826)
        value = copy.deepcopy(self.value); value["profiles"].insert(self.windows + 1, extra)
        with self.assertRaisesRegex(ValueError, "Private chunk contact"): profiles.validate(value)
        rva = next(h["rva"] for h in extra["hooks"] if h["role"] == "chunk-heat")
        with unittest.mock.patch.dict(profiles.CHUNK_HEAT_LOCATIONS["windows-x64"], {"e" * 64: rva}):
            profiles.validate(value)

    def test_invalid_trampoline_storage_rejected(self):
        original=self.value["profiles"][self.linux]["trampoline_storage"]
        for update in ({"rva": original["rva"]-16}, {"bytes": original["bytes"]+16},
                       {"bytes": -1}, {"bytes": True}, {"bytes": 1 << 64},
                       {"page_bytes": 8192}, {"fill_byte": 1}, {"sha256": "0"*64},
                       {"load_segment_memory_bytes": 1 << 64}, {"load_segment_file_offset": 1}):
            with self.subTest(update=update):
                value=copy.deepcopy(self.value)
                value["profiles"][self.linux]["trampoline_storage"].update(update)
                with self.assertRaises(ValueError): profiles.validate(value)
        value=copy.deepcopy(self.value);del value["profiles"][self.linux]["trampoline_storage"]
        with self.assertRaises(ValueError): profiles.validate(value)

    @staticmethod
    def elf(flags=5, memory=0x1a1, overlap=False):
        data=bytearray(0x3000)
        data[:6]=b"\x7fELF\x02\x01"
        struct.pack_into("<H",data,18,62)
        struct.pack_into("<Q",data,32,64)
        struct.pack_into("<HH",data,54,56,2)
        struct.pack_into("<IIQQQQQQ",data,64,1,flags,0x1000,0x1000,0,0x1a1,memory,4096)
        struct.pack_into("<IIQQQQQQ",data,120,1,4,0x2000,0x2000 if not overlap else 0x11b0,0,0x1000,0x1000,4096)
        return data

    def test_elf_padding_excludes_allocated_bytes_and_other_segments(self):
        data=self.elf()
        data[0x11a0]=0xcc  # Last allocated byte belongs to the program.
        result=profiles.linux_trampoline_storage(data)
        self.assertEqual((result["rva"],result["bytes"]),(0x11b0,0xe50))
        self.assertEqual(result["sha256"],profiles.sha(bytes(0xe50)))
        data[0x11b0]=1
        with self.assertRaises(ValueError): profiles.linux_trampoline_storage(data)
        for invalid in (self.elf(flags=7),self.elf(memory=0x1a2),self.elf(overlap=True)):
            with self.assertRaises(ValueError): profiles.linux_trampoline_storage(invalid)

    def test_elf_program_header_bounds_rejected(self):
        data=self.elf()
        struct.pack_into("<Q",data,32,len(data))
        with self.assertRaises(ValueError): profiles.linux_trampoline_storage(data)
        data=self.elf();struct.pack_into("<H",data,54,64)
        with self.assertRaises(ValueError): profiles.linux_trampoline_storage(data)


if __name__ == "__main__": unittest.main()


def identity_pe(stamp=0x11111111, checksum=0x22222222, guid=b"\x33" * 16, code=None):
    """Synthetic PE32+ shared by native/tests/oni_image_identity_tests.cpp."""
    image = bytearray((i * 7 + 3) & 0xFF for i in range(0x400))
    image[0:2] = b"MZ"; struct.pack_into("<I", image, 60, 0x80); image[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", image, 0x84, 0x8664, 1, stamp, 0, 0, 240, 0x2022)
    struct.pack_into("<H", image, 0x98, 0x20B); struct.pack_into("<I", image, 0x98 + 64, checksum)
    struct.pack_into("<I", image, 0x98 + 108, 16)
    directories = [(0, 0)] * 16; directories[0] = (0x1000, 40); directories[6] = (0x1100, 28)
    for index, (rva, size) in enumerate(directories):
        struct.pack_into("<II", image, 0x98 + 112 + 8 * index, rva, size)
    image[0x188:0x190] = b".text\0\0\0"; struct.pack_into("<IIII", image, 0x188 + 8, 0x200, 0x1000, 0x200, 0x200)
    struct.pack_into("<I", image, 0x204, stamp)
    struct.pack_into("<IIHHIIII", image, 0x300, 0, stamp, 0, 0, 2, 24, 0x1180, 0x380)
    image[0x380:0x398] = b"RSDS" + guid + struct.pack("<I", 7)
    if code is not None:
        image[0x3F0] = code
    return bytes(image)


def identity_elf(build_id=b"\x44" * 20, code=None):
    """Synthetic ELF64 shared by native/tests/oni_image_identity_tests.cpp."""
    image = bytearray((i * 7 + 3) & 0xFF for i in range(0x200))
    image[0:7] = b"\x7fELF\x02\x01\x01"
    struct.pack_into("<HHI", image, 16, 3, 62, 1); struct.pack_into("<Q", image, 32, 64)
    struct.pack_into("<HHH", image, 52, 64, 56, 1)
    struct.pack_into("<IIQQQQQQ", image, 64, 4, 4, 0x100, 0x100, 0x100, 36, 36, 4)
    struct.pack_into("<III", image, 0x100, 4, 20, 3); image[0x10C:0x110] = b"GNU\0"; image[0x110:0x124] = build_id
    if code is not None:
        image[0x1F0] = code
    return bytes(image)


def revision_pe(revision=0x000BA879, signed=False, stamp=0x11111111, code=None, executable=True):
    """identity_pe with an executable .text whose bytes at RVA 0x1010 hold
    the revision constant (`mov eax, imm32` at 0x100F), optionally signed: a
    0x20-byte certificate appended and its directory entry set. Shared by
    native/tests/oni_image_identity_tests.cpp."""
    image = bytearray(identity_pe(stamp=stamp, code=code))
    if executable:
        struct.pack_into("<I", image, 0x188 + 36, 0x60000020)
    image[0x20F] = 0xB8; struct.pack_into("<I", image, 0x210, revision); image[0x214] = 0xC3
    if signed:
        struct.pack_into("<II", image, 0x98 + 112 + 32, 0x400, 0x20)
        struct.pack_into("<I", image, 0x98 + 64, 0x5A5A5A5A)
        image += bytes((0xA0 + i) & 0xFF for i in range(0x20))
    return bytes(image)


REVISION_SITE = (0x1010, 4)


class RevisionMaskedIdentityTests(unittest.TestCase):
    def test_revision_and_signature_only_are_masked(self):
        masked = profiles.revision_masked_identity(revision_pe(), *REVISION_SITE)
        self.assertEqual(masked, REVISION_MASKED_IDENTITY)
        for other in (revision_pe(revision=0x000BAC21), revision_pe(revision=0x000BAC21, signed=True), revision_pe(signed=True, stamp=0x5EED)):
            self.assertEqual(profiles.revision_masked_identity(other, *REVISION_SITE), masked)
        # The exact identity still tells them apart.
        self.assertNotEqual(profiles.normalized_identity(revision_pe(revision=0x000BAC21)), profiles.normalized_identity(revision_pe()))
        self.assertNotEqual(profiles.normalized_identity(revision_pe(signed=True)), profiles.normalized_identity(revision_pe()))
        # Any other byte, the instruction around the constant, or a site one byte off is not masked.
        self.assertNotEqual(profiles.revision_masked_identity(revision_pe(code=0), *REVISION_SITE), masked)
        changed = bytearray(revision_pe()); changed[0x214] = 0xC2
        self.assertNotEqual(profiles.revision_masked_identity(bytes(changed), *REVISION_SITE), masked)
        self.assertNotEqual(profiles.revision_masked_identity(revision_pe(), 0x1011, 4), masked)

    def test_malformed_sites_and_signatures_are_refused(self):
        trailing = revision_pe(signed=True) + b"\0"
        for data, site in ((revision_pe(executable=False), REVISION_SITE), (revision_pe(), (0x3000, 4)), (revision_pe(), (0x1010, 0)),
                           (trailing, REVISION_SITE), (identity_elf(), REVISION_SITE)):
            with self.assertRaises(ValueError):
                profiles.revision_masked_identity(data, *site)

    def test_installed_windows_images_are_carried(self):
        """763796, 764025 and 764961 differ only in the revision constant and
        (764961) the signature; a byte changed elsewhere is refused."""
        value = json.loads(profiles.PROFILE.read_text())
        images = {}
        for build, folder in ((763796, "OxygenNotIncluded-763796"), (764025, "OxygenNotIncluded-764025"), (764961, "OxygenNotIncluded-764961"), (766087, "OxygenNotIncluded-766087"), (766861, "OxygenNotIncluded")):
            path = Path("/mnt/data/share/oni") / folder / "OxygenNotIncluded_Data/Plugins/x86_64/SimDLL.dll"
            if path.is_file():
                images[build] = path.read_bytes()
        if len(images) < 2:
            self.skipTest("fewer than two Windows SimDLL copies of 763796, 764025 and 764961 are on this machine")
        carried = [p for p in value["profiles"] if p.get("revision_masked_identity") and p.get("oni_build") in (763796, 764025)]
        self.assertTrue(carried)
        site = carried[0]["revision_site"]
        masked = {build: profiles.revision_masked_identity(data, site["rva"], site["bytes"]) for build, data in images.items()}
        self.assertEqual(len(set(masked.values())), 1, masked)
        self.assertEqual(next(iter(masked.values())), carried[0]["revision_masked_identity"])
        data = bytearray(next(iter(images.values())))
        sections = profiles.pe_sections(bytes(data))
        offset = profiles.file_offset(sections, site["rva"] + 0x100, 1, executable=True)
        data[offset] ^= 0xFF
        self.assertNotEqual(profiles.revision_masked_identity(bytes(data), site["rva"], site["bytes"]), carried[0]["revision_masked_identity"])


# The C++ test asserts these same values.
PE_IDENTITY = "46826a46eff2245d599daf8a4d07190d561347d63c188e18e265bea5c6838a25"
ELF_IDENTITY = "78245165da47cdd954305d070ccdf123e9fa4721c9433930335c0147f399f623"
REVISION_MASKED_IDENTITY = "4e1ab008fb681af99af7ec5cc039c1d9c1465a65423e67beaa83c0df58d542a1"


class NormalisedIdentityTests(unittest.TestCase):
    def test_stamps_are_ignored_and_code_is_not(self):
        pe = profiles.normalized_identity(identity_pe())
        self.assertEqual(profiles.normalized_identity(identity_pe(stamp=0x5EED, checksum=9, guid=b"\x99" * 16)), pe)
        self.assertNotEqual(profiles.normalized_identity(identity_pe(code=0)), pe)
        self.assertNotEqual(pe, profiles.sha(identity_pe()))
        elf = profiles.normalized_identity(identity_elf())
        self.assertEqual(profiles.normalized_identity(identity_elf(build_id=b"\x01" * 20)), elf)
        self.assertNotEqual(profiles.normalized_identity(identity_elf(code=0)), elf)
        self.assertEqual((pe, elf), (PE_IDENTITY, ELF_IDENTITY))

    def test_malformed_images_are_refused(self):
        for data in (b"", b"MZ" + bytes(10), identity_pe()[:0x300], b"\x7fELF\x02\x01" + bytes(20), b"plain"):
            with self.assertRaises(ValueError):
                profiles.normalized_identity(data)

    def test_committed_profiles_carry_identities(self):
        value = json.loads(profiles.PROFILE.read_text())
        profiles.validate(value)
        changed = json.loads(json.dumps(value)); changed["profiles"][0]["native_identity"] = changed["profiles"][1]["native_identity"]
        with self.assertRaises(ValueError):
            profiles.validate(changed)
        accumulated = json.loads(json.dumps(value)); extra = json.loads(json.dumps(value["profiles"][0]))
        extra["native_identity"] = "f" * 64; extra["oni_build"] = 744826
        accumulated["profiles"].insert(1, extra)
        profiles.validate(accumulated)
        header = profiles.header(accumulated)
        self.assertEqual(header.count("744826U"), 1)
        self.assertIn("profile_1_hooks", header)


# The private installations of each verified build, first the 744825 ones.
GAMES = {"windows-x64": [Path("/mnt/data/share/oni/OxygenNotIncluded-744825/OxygenNotIncluded_Data/Plugins/x86_64/SimDLL.dll"),
                         Path("/mnt/data/share/oni/OxygenNotIncluded-763796/OxygenNotIncluded_Data/Plugins/x86_64/SimDLL.dll"),
                         Path("/mnt/data/share/oni/OxygenNotIncluded-764025/OxygenNotIncluded_Data/Plugins/x86_64/SimDLL.dll"),
                         Path("/mnt/data/share/oni/OxygenNotIncluded-764961/OxygenNotIncluded_Data/Plugins/x86_64/SimDLL.dll"),
                         Path("/mnt/data/share/oni/OxygenNotIncluded/OxygenNotIncluded_Data/Plugins/x86_64/SimDLL.dll")],
         "linux-x64": [Path("/mnt/data/share/oni/OxygenNotIncluded-linux-744825/OxygenNotIncluded_Data/Plugins/libSimDLL.so")]}


class InstalledImageControls(unittest.TestCase):
    """Synthetic changes to the private verified images (skipped without them)."""

    def image(self, platform, identity=None):
        for path in GAMES[platform]:
            if path.is_file():
                data = bytearray(path.read_bytes())
                if identity is None or profiles.normalized_identity(bytes(data)) == identity:
                    return data
        return None

    def test_identity_ignores_stamps_and_catches_code(self):
        value = json.loads(profiles.PROFILE.read_text())
        checked = 0
        for profile in value["profiles"]:
            data = self.image(profile["platform"], profile["native_identity"])
            if data is None:
                continue  # that build's licensed image is not kept here
            checked += 1
            self.assertEqual(profiles.normalized_identity(bytes(data)), profile["native_identity"])
            hook = profile["hooks"][3]
            if profile["platform"] == "windows-x64":
                pe = struct.unpack_from("<I", data, 60)[0]
                restamped = bytearray(data); struct.pack_into("<I", restamped, pe + 8, 0x12345678)
                self.assertEqual(profiles.normalized_identity(bytes(restamped)), profile["native_identity"])
                offset = profiles.file_offset(profiles.pe_sections(bytes(data)), hook["rva"], 32)
            else:
                segments = profiles.linux_load_segments(bytes(data))
                offset = profiles.file_offset([(s["rva"], s["file_offset"], s["file_bytes"], 0) for s in segments], hook["rva"], 32)
            changed = bytearray(data); changed[offset + 5] ^= 0xFF
            self.assertNotEqual(profiles.normalized_identity(bytes(changed)), profile["native_identity"])
            elsewhere = bytearray(data); elsewhere[len(data) // 2] ^= 0x01
            self.assertNotEqual(profiles.normalized_identity(bytes(elsewhere)), profile["native_identity"])
        if not checked:
            self.skipTest("no licensed SimDLL of a verified profile is available")

    def test_every_installed_linux_image_is_verified(self):
        """libSimDLL.so has stayed byte for byte the same file through 764961."""
        value = json.loads(profiles.PROFILE.read_text())
        identities = {p["native_identity"] for p in value["profiles"] if p["platform"] == "linux-x64"}
        found = [path for folder in Path("/mnt/data/share/oni").glob("OxygenNotIncluded-linux*")
                 for path in (folder / "OxygenNotIncluded_Data/Plugins/x86_64/libSimDLL.so", folder / "OxygenNotIncluded_Data/Plugins/libSimDLL.so")
                 if path.is_file()] if Path("/mnt/data/share/oni").is_dir() else []
        if not found:
            self.skipTest("no licensed Linux installation on this machine")
        for path in found:
            self.assertIn(profiles.normalized_identity(path.read_bytes()), identities, path)

    def test_backend_probe_accepts_only_verified_images(self):
        import ctypes, os, shutil, tempfile
        library = os.environ.get("MA_TEST_ONI_BACKEND_LIBRARY")
        if not library or not Path(library).is_file():
            self.skipTest("set MA_TEST_ONI_BACKEND_LIBRARY to a built libmixed_atmospheres_oni.so")
        data = self.image("linux-x64")
        if data is None:
            self.skipTest("licensed linux-x64 SimDLL not available")
        backend = ctypes.CDLL(library)
        backend.ma_oni_last_error.restype = ctypes.c_char_p
        backend.ma_oni_selected_profile.restype = ctypes.c_char_p

        class Config(ctypes.Structure):
            _fields_ = [("size", ctypes.c_uint32), ("version", ctypes.c_uint32), ("flags", ctypes.c_uint32),
                        ("reserved", ctypes.c_uint32), ("game", ctypes.c_char_p)]
        status = (ctypes.c_uint8 * 528)()
        ctypes.cast(status, ctypes.POINTER(ctypes.c_uint32))[0] = 528
        ctypes.cast(status, ctypes.POINTER(ctypes.c_uint32))[1] = 4

        def probe(image):
            with tempfile.TemporaryDirectory() as folder:
                plugins = Path(folder) / "OxygenNotIncluded_Data/Plugins"; plugins.mkdir(parents=True)
                (plugins / "libSimDLL.so").write_bytes(bytes(image))
                config = Config(24, 4, 1, 0, folder.encode())
                return backend.ma_oni_probe(ctypes.byref(config), status), backend.ma_oni_last_error().decode()
        self.assertEqual(probe(data)[0], 0)
        self.assertTrue(backend.ma_oni_selected_profile().decode().startswith("verified (the image of build "))
        stamped = bytearray(data)
        note = bytes(stamped).find(b"GNU\0", 0, 4096)
        self.assertGreater(note, 0)
        stamped[note + 4:note + 24] = bytes(range(20))  # a different build-id only
        self.assertEqual(probe(stamped)[0], 0)
        changed = bytearray(data); changed[len(data) // 2] ^= 0x01
        result, message = probe(changed)
        self.assertEqual(result, 2)
        self.assertIn("not a verified image", message)
