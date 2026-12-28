"""Exercise the optional POSIX worker cache against real filesystem changes."""
import ctypes as c
import hashlib
import os
from pathlib import Path
import sys
import tempfile


def exercise(library):
    dll = c.CDLL(str(library))
    watch = dll.ap_watch_files
    watch.argtypes, watch.restype = [c.c_int], None
    begin, end = dll.ap_cache_begin, dll.ap_cache_end
    begin.argtypes = [c.c_char_p, c.c_char_p]
    end.argtypes, end.restype = [], None
    record, known = dll.ap_cache_record, dll.ap_cache_known
    record.argtypes = [c.c_char_p, c.c_void_p, c.c_int]
    known.argtypes = [c.c_char_p, c.c_int]
    pack, publish = dll.ap_fits_pack, dll.ap_fits_publish_watched
    pack.argtypes = [c.c_void_p, c.c_int, c.c_void_p, c.c_int, c.c_int, c.c_void_p]
    publish.argtypes = [c.c_char_p, c.c_void_p, c.c_int, c.c_void_p]
    key = b"5" * 64
    out = c.create_string_buffer(4096)
    payload = b"test frame" * 8192
    digest = hashlib.sha256(payload).hexdigest().encode()

    with tempfile.TemporaryDirectory() as root:
        recipes, objects = Path(root) / "recipes", Path(root) / "objects"
        recipes.mkdir()
        objects.mkdir()
        recipe = recipes / (key.decode() + ".json")
        image = objects / (digest.decode() + ".fits")
        image.write_bytes(payload)

        def start():
            assert begin(bytes(recipes), bytes(objects)) == 1

        def read():
            count = record(key, out, 4096)
            return out.raw[:count]

        opened = len(os.listdir("/dev/fd"))
        assert not begin(bytes(recipes), bytes(objects))
        watch(1)
        try:
            # A producer may only seed the live object table with bytes from
            # its own pack, after checking the entire newly published file.
            start()
            length = 2880 * 101
            count = (length - 2880) // 4
            pixels = (c.c_uint64 * count)()
            pixels[count - 1] = 0x3f800000
            packed = c.create_string_buffer(length)
            result = c.create_string_buffer(32)
            assert pack(packed, length, pixels, count, 2880, result)
            assert hashlib.sha256(packed.raw).digest() == result.raw
            name = result.raw.hex().encode()
            created = objects / (name.decode() + ".fits")
            mirror = Path(root) / created.name
            admission = publish(bytes(created), packed, length, result)
            assert admission == 2 or (admission == 1 and not created.stat().st_ctime_ns % 10**9)
            assert known(name, length) and created.read_bytes() == packed.raw
            assert publish(bytes(mirror), packed, length, result) == 1
            end()
            stamp = created.stat()
            with created.open("r+b") as f:
                f.seek(-3, os.SEEK_END)
                f.write(b"!")
            os.utime(created, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
            start()
            assert not known(name, length)
            assert publish(bytes(created), packed, length, result) in (1, 2)
            assert known(name, length)
            end()
            created.unlink()
            start()
            assert not known(name, length)
            assert not record(b"../oops", out, 4096)
            assert not known(key, len(payload))
            assert not known(digest, len(payload) + 1)
            assert not read()
            end()
            for i in range(16):
                recipe.write_bytes(bytes([i]) * 140)
                start()
                assert known(digest, len(payload))
                assert read() == bytes([i])*140
                assert read() == bytes([i])*140
                end()
                for path, new in ((recipe, b"x"*140), (image, b"$"*len(payload))):
                    old = path.stat()
                    if i % 2:
                        tmp = Path(root) / "temp"
                        tmp.write_bytes(new)
                        os.replace(tmp, path)
                    else:
                        path.write_bytes(new)
                    os.utime(path, ns=(old.st_atime_ns, old.st_mtime_ns))
                start()
                assert not known(digest, len(payload))
                assert read() == b"x"*140
                end()
                image.write_bytes(payload)

            # Neither a different file with the same name nor a symlink to
            # the correct content can serve as evidence for the original.
            for p in (recipe, image):
                original = p.with_suffix(".saved")
                p.rename(original)
                p.symlink_to(original)
            start()
            assert not read() and not known(digest, len(payload))
            end()
            recipe.unlink()
            recipe.write_bytes(b"x"*4097)
            start()
            assert not read()
            end()
            assert not record(key, out, 4096)
            assert not known(digest, len(payload))
        finally:
            end()
            watch(0)
        assert len(os.listdir("/dev/fd")) == opened
        print("Verified watched frames and records, file replacements, restored timestamps, links and descriptor cleanup")


if __name__ == "__main__":
    exercise(Path(sys.argv[1]).resolve(strict=True))
