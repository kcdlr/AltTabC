"""Measure the blue box and the paired arrows in an icon image."""

import argparse
import ctypes
from io import BytesIO
from pathlib import Path
from struct import pack, unpack_from

from PIL import Image


def icon_from_exe(path: Path) -> bytes:
    """Reconstruct the first ICO group from a Windows executable's resources."""
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.LoadLibraryExW.argtypes = (ctypes.c_wchar_p, ctypes.c_void_p, ctypes.c_uint)
    kernel.LoadLibraryExW.restype = ctypes.c_void_p
    kernel.FindResourceW.argtypes = (ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p)
    kernel.FindResourceW.restype = ctypes.c_void_p
    kernel.SizeofResource.argtypes = (ctypes.c_void_p, ctypes.c_void_p)
    kernel.SizeofResource.restype = ctypes.c_uint
    kernel.LoadResource.argtypes = (ctypes.c_void_p, ctypes.c_void_p)
    kernel.LoadResource.restype = ctypes.c_void_p
    kernel.LockResource.argtypes = (ctypes.c_void_p,)
    kernel.LockResource.restype = ctypes.c_void_p
    kernel.FreeLibrary.argtypes = (ctypes.c_void_p,)
    handle = kernel.LoadLibraryExW(str(path.resolve()), None, 2)  # LOAD_LIBRARY_AS_DATAFILE
    if not handle:
        raise OSError(ctypes.get_last_error(), f"Cannot open executable: {path}")

    def resource(kind: int, identifier: int) -> bytes:
        entry = kernel.FindResourceW(handle, ctypes.c_void_p(identifier), ctypes.c_void_p(kind))
        if not entry:
            raise OSError(ctypes.get_last_error(), f"Missing icon resource {kind}/{identifier}")
        loaded = kernel.LoadResource(handle, entry)
        address = kernel.LockResource(loaded)
        if not address:
            raise OSError(ctypes.get_last_error(), f"Cannot read icon resource {kind}/{identifier}")
        return ctypes.string_at(address, kernel.SizeofResource(handle, entry))

    try:
        group = resource(14, 1)  # RT_GROUP_ICON, resource 1 in version.rc
        reserved, kind, count = unpack_from("<HHH", group)
        if reserved != 0 or kind != 1 or count == 0:
            raise ValueError("Invalid executable icon group")
        entries = []
        images = []
        offset = 6 + 16 * count
        for index in range(count):
            width, height, colors, zero, planes, bits, length, identifier = unpack_from(
                "<BBBBHHIH", group, 6 + 14 * index
            )
            data = resource(3, identifier)  # RT_ICON
            if len(data) != length:
                raise ValueError(f"Icon resource {identifier} has an unexpected length")
            entries.append(pack("<BBBBHHII", width, height, colors, zero, planes, bits, length, offset))
            images.append(data)
            offset += length
        return pack("<HHH", 0, 1, count) + b"".join(entries) + b"".join(images)
    finally:
        kernel.FreeLibrary(handle)


def bounds(image: Image.Image, region: str) -> tuple[int, int, int, int]:
    rgba = image.convert("RGBA")
    width, height = rgba.size
    pixels = rgba.load()
    left, top, right, bottom = width, height, -1, -1
    for y in range(height):
        for x in range(width):
            red, green, blue, alpha = pixels[x, y]
            if region == "artwork":
                included = alpha >= 32
            elif region == "blue":
                included = alpha >= 128 and red < 80 and 50 < green < 180 and blue > 150
            else:
                raise ValueError(f"Unknown region: {region}")
            if included:
                left = min(left, x)
                top = min(top, y)
                right = max(right, x)
                bottom = max(bottom, y)
    if right < left:
        raise ValueError(f"No pixels found for {region}")
    return left, top, right + 1, bottom + 1


def margins(image: Image.Image, region: str) -> tuple[int, int, int, int]:
    left, top, right, bottom = bounds(image, region)
    return left, top, image.width - right, image.height - bottom


def arrow_geometry(blue: Image.Image, arrows: Image.Image) -> tuple[float, ...]:
    """Return box offset, opposing gaps, and alpha-weighted arrow center offset."""
    if blue.size != arrows.size or blue.width != blue.height:
        raise ValueError("Blue box and arrow mask must have the same square dimensions")
    box_left, box_top, box_right, box_bottom = bounds(blue, "blue")
    mask = arrows.getchannel("A")
    arrow_box = mask.point(lambda alpha: 255 if alpha >= 128 else 0).getbbox()
    if arrow_box is None:
        raise ValueError("No arrow pixels found")
    left, top, right, bottom = arrow_box
    weights = list(mask.getdata())
    total = sum(weights)
    centroid_x = sum((index % arrows.width + 0.5) * alpha for index, alpha in enumerate(weights)) / total
    centroid_y = sum((index // arrows.width + 0.5) * alpha for index, alpha in enumerate(weights)) / total
    box_x = (box_left + box_right) / 2
    box_y = (box_top + box_bottom) / 2
    return (
        box_x - blue.width / 2,
        box_y - blue.height / 2,
        left - box_left,
        box_right - right,
        top - box_top,
        box_bottom - bottom,
        centroid_x - box_x,
        centroid_y - box_y,
    )


def validate_arrows(blue: Image.Image, arrows: Image.Image) -> tuple[float, ...]:
    values = arrow_geometry(blue, arrows)
    box_dx, box_dy, left, right, top, bottom, ink_dx, ink_dy = values
    if abs(box_dx) > 1 or abs(box_dy) > 1:
        raise ValueError(f"Blue box is off center: {values}")
    if min(left, right, top, bottom) < 0:
        raise ValueError(f"Arrows extend beyond blue box: {values}")
    if abs(left - right) > 1 or abs(top - bottom) > 1:
        raise ValueError(f"Arrow gaps are asymmetric: {values}")
    if abs(ink_dx) > 1 or abs(ink_dy) > 1:
        raise ValueError(f"Arrow centroid is off center: {values}")
    return values


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, help="PNG, ICO, or Windows EXE to measure")
    parser.add_argument("--arrow-mask", type=Path, help="Isolated arrow PNG for a single image")
    parser.add_argument("--arrow-mask-dir", type=Path, help="Directory of size-named arrow PNGs for an ICO")
    parser.add_argument("--expected-ico", type=Path, help="Require the EXE icon to match this ICO byte for byte")
    args = parser.parse_args()
    if args.arrow_mask and args.arrow_mask_dir:
        parser.error("Use only one arrow mask option")
    if args.image.suffix.lower() == ".exe":
        embedded = icon_from_exe(args.image)
        if args.expected_ico and embedded != args.expected_ico.read_bytes():
            raise ValueError("The executable icon differs from the expected ICO")
        source = Image.open(BytesIO(embedded))
    else:
        if args.expected_ico:
            parser.error("--expected-ico requires an EXE")
        source = Image.open(args.image)
    sizes = sorted(source.ico.sizes()) if source.format == "ICO" else [source.size]
    print("size       region    left  top  right  bottom  horizontal_delta  vertical_delta")
    for size in sizes:
        image = source.ico.getimage(size) if source.format == "ICO" else source
        for region in ("artwork", "blue"):
            left, top, right, bottom = margins(image, region)
            print(f"{size[0]:>3}x{size[1]:<3}   {region:<7}  {left:>4}  {top:>3}  {right:>5}  {bottom:>6}  {left-right:>16}  {top-bottom:>14}")
        mask_path = args.arrow_mask_dir / f"{size[0]}.png" if args.arrow_mask_dir else args.arrow_mask
        if mask_path:
            with Image.open(mask_path) as arrow_mask:
                values = validate_arrows(image, arrow_mask)
            print(f"  box offset={values[:2]}  arrow gaps={values[2:6]}"
                  f"  centroid offset=({values[6]:.2f}, {values[7]:.2f})")


if __name__ == "__main__":
    main()
