"""Generate the Windows application icon from the active tray icon geometry."""

import argparse
from io import BytesIO
from pathlib import Path
from struct import pack

from PIL import Image, ImageDraw

from icon_geometry import arrow_geometry, bounds, margins, validate_arrows


ARROW_OFFSET = (-1.0, -1.2)
ICON_SIZES = (16, 24, 32, 48, 64, 256)


def render_layers(size: int, arrow_offset: tuple[float, float]) -> tuple[Image.Image, Image.Image]:
    scale = size * 4 / 32
    canvas_size = size * 4
    image = Image.new("RGBA", (canvas_size, canvas_size), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    arrows = Image.new("RGBA", image.size, (0, 0, 0, 0))
    arrow_draw = ImageDraw.Draw(arrows)

    def box(x: float, y: float, width: float, height: float) -> tuple[float, ...]:
        return (x * scale, y * scale, (x + width) * scale, (y + height) * scale)

    draw.rounded_rectangle(
        box(3.0, 4.0, 28.0, 25.0),
        radius=5.0 * scale,
        fill=(0, 120, 215, 255),
        outline=(255, 255, 255, 210),
        width=max(1, round(1.2 * scale)),
    )

    glyph_width = max(1, round(2.4 * scale))
    for points in (
        ((9.0, 13.5), (26.5, 13.5)),
        ((22.0, 9.0), (26.5, 13.5)),
        ((22.0, 18.0), (26.5, 13.5)),
        ((27.0, 22.0), (9.5, 22.0)),
        ((14.0, 17.5), (9.5, 22.0)),
        ((14.0, 26.5), (9.5, 22.0)),
    ):
        shifted = [((x + arrow_offset[0]) * scale, (y + arrow_offset[1]) * scale) for x, y in points]
        arrow_draw.line(shifted, fill="white", width=glyph_width, joint="curve")
        for x, y in points:
            radius = glyph_width / 2
            center_x = (x + arrow_offset[0]) * scale
            center_y = (y + arrow_offset[1]) * scale
            arrow_draw.ellipse(
                (center_x - radius, center_y - radius, center_x + radius, center_y + radius),
                fill="white",
            )

    content_size = round(canvas_size * 0.9)
    content = image.resize((content_size, content_size), Image.Resampling.LANCZOS)
    arrow_content = arrows.resize((content_size, content_size), Image.Resampling.LANCZOS)
    visible = bounds(content, "blue")
    x = round((canvas_size - (visible[0] + visible[2])) / 2)
    y = round((canvas_size - (visible[1] + visible[3])) / 2)
    image = Image.new("RGBA", (canvas_size, canvas_size), (0, 0, 0, 0))
    image.alpha_composite(content, (x, y))
    arrows = Image.new("RGBA", (canvas_size, canvas_size), (0, 0, 0, 0))
    arrows.alpha_composite(arrow_content, (x, y))
    image = image.resize((size, size), Image.Resampling.LANCZOS)
    arrows = arrows.resize((size, size), Image.Resampling.LANCZOS)
    return image, arrows


def render_icon(size: int) -> bytes:
    image, arrows = render_layers(size, ARROW_OFFSET)
    for region in ("blue", "artwork"):
        left, top, right, bottom = margins(image, region)
        if abs(left - right) > 1 or abs(top - bottom) > 1:
            raise ValueError(f"The {size}px {region} is not centered: {(left, top, right, bottom)}")
    validate_arrows(image, arrows)
    image.alpha_composite(arrows)
    output = BytesIO()
    image.save(output, format="PNG")
    return output.getvalue()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mask-dir", type=Path, help="Write the isolated arrow masks for measurement")
    args = parser.parse_args()
    for size in ICON_SIZES:
        before = arrow_geometry(*render_layers(size, (0, 0)))
        after = arrow_geometry(*render_layers(size, ARROW_OFFSET))
        print(f"{size:>3}px  before={tuple(round(value, 2) for value in before)}"
              f"  after={tuple(round(value, 2) for value in after)}")
    images = [render_icon(size) for size in ICON_SIZES]
    if args.mask_dir:
        args.mask_dir.mkdir(parents=True, exist_ok=True)
        for size in ICON_SIZES:
            _, arrows = render_layers(size, ARROW_OFFSET)
            arrows.save(args.mask_dir / f"{size}.png")
    header = pack("<HHH", 0, 1, len(images))
    offset = len(header) + 16 * len(images)
    entries = []
    for size, data in zip(ICON_SIZES, images):
        entries.append(pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), offset))
        offset += len(data)
    destination = Path(__file__).resolve().parents[1] / "src" / "app.ico"
    destination.write_bytes(header + b"".join(entries) + b"".join(images))
    print(destination)


if __name__ == "__main__":
    main()
