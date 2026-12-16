"""The application image a Kite release carries for the Bridle co-processor, and its check against the configured board.

A Kite release (repository laberning/kite, tag `vX.Y.Z`) ships per board `kite-<version>-<environment>.image`, the
application behind Bridle's image header (SPECIFICATION §3.3), and `SHA256SUMS`. This module fetches and verifies such
an image (or reads a local one), checks its header against the configured board, and renders the C++ header the hub
carries. It is a leaf module: it imports no other module of this component, and the fetch it is given is
firmware_fetch.cached_http_fetch().
"""

import hashlib
import re
from dataclasses import dataclass
from pathlib import Path

from esphome.helpers import cpp_string_escape

#: The PlatformIO environments of Kite's boards, as `scripts/release_files.py` of Kite lists them (its `BOARDS`).
BOARD_ENVIRONMENTS = (
    "feather_nrf52840",
    "itsybitsy_nrf52840",
    "xiao_nrf52840",
    "xiao_nrf52840_sx1262",
)

RELEASE_REPOSITORY = "https://github.com/laberning/kite"
TAG_PATTERN = re.compile(r"^v\d+\.\d+\.\d+(?:[-+][0-9A-Za-z.\-+]+)?$")

# Layout of the image header (SPECIFICATION §3.3): magic, header version, application protocol, length, SHA-256,
# board, version, then 64 reserved bytes.
IMAGE_MAGIC = b"BRIM"
IMAGE_HEADER_VERSION = 1
IMAGE_HEADER_BYTES = 171
_TEXT_BYTES = 32
_OFFSET_VERSION = 4
_OFFSET_PROTO = 5
_OFFSET_LENGTH = 7
_OFFSET_HASH = 11
_OFFSET_BOARD = _OFFSET_HASH + 32
_OFFSET_FW_VERSION = _OFFSET_BOARD + _TEXT_BYTES


class KiteFirmwareError(Exception):
    """A release image that cannot be used; the text says what to change."""


def asset_not_found(url):
    """The error for a release URL that does not exist (HTTP 404), as firmware_fetch.cached_http_fetch() raises it."""
    return KiteFirmwareError(f"{url} does not exist: check the release tag and the board")


#: The header the hub's C++ takes its protocol version from (generated from a Bridle release by
#: scripts/bridle-update.sh).
PROTOCOL_HEADER = Path(__file__).with_name("radio_bridle_protocol.h")
_PROTO_RE = {name: re.compile(rf"static constexpr uint8_t {name} = (\d+);") for name in ("PROTO_MAJOR", "PROTO_MINOR")}


def hub_protocol(header=PROTOCOL_HEADER):
    """The Bridle protocol `(major, minor)` this hub speaks: the very constants the C++ driver compiles with."""
    text = header.read_text()
    found = [_PROTO_RE[name].search(text) for name in ("PROTO_MAJOR", "PROTO_MINOR")]
    if not all(found):
        raise KiteFirmwareError(f"{header.name} names no PROTO_MAJOR and PROTO_MINOR")
    return int(found[0].group(1)), int(found[1].group(1))


def version_accepted(host, coproc):
    """Whether a host speaking protocol @p host accepts a co-processor reporting @p coproc (SPECIFICATION §10.2): while
    the major version is 0 both numbers must be equal, from 1 on the majors must be equal."""
    if host[0] != coproc[0]:
        return False
    return host[0] != 0 or host[1] == coproc[1]


def check_protocol(image, host=None):
    """Refuse @p image when the hub would refuse its firmware at the next handshake: the update would leave a
    co-processor the hub cannot use. @p host is the hub's protocol (default: hub_protocol())."""
    host = host if host is not None else hub_protocol()
    if not version_accepted(host, image.proto):
        raise KiteFirmwareError(
            f"the image's firmware speaks Bridle {image.proto[0]}.{image.proto[1]}, this hub speaks "
            f"{host[0]}.{host[1]} and would refuse it: use a Kite release for Bridle {host[0]}.{host[1]}"
        )
    return image


def board_name(environment):
    """The `board` a Kite environment reports in its `ready` and writes into its image header.

    Kite names a board in its header src/boards/<environment>.h with the environment name, underscores written as
    hyphens (`xiao_nrf52840_sx1262` is `xiao-nrf52840-sx1262`); this is the one place the hub derives it.
    """
    if environment not in BOARD_ENVIRONMENTS:
        raise KiteFirmwareError(f"unknown board {environment!r}: use one of {', '.join(BOARD_ENVIRONMENTS)}")
    return environment.replace("_", "-")


def validate_tag(tag):
    """The release tag, or KiteFirmwareError when it is not a `vX.Y.Z` tag."""
    if not TAG_PATTERN.match(tag):
        raise KiteFirmwareError(f"{tag!r} is not a Kite release tag (expected vX.Y.Z)")
    return tag


def image_name(tag, environment):
    """The release asset of a board's image: `kite-<version>-<environment>.image`."""
    return f"kite-{validate_tag(tag)[1:]}-{environment}.image"


def asset_url(tag, name):
    """The download URL of the release asset @p name."""
    return f"{RELEASE_REPOSITORY}/releases/download/{tag}/{name}"


def parse_sums(text):
    """The `{file name: sha256}` map of a SHA256SUMS file (`<hex>  <name>` lines)."""
    sums = {}
    for line in text.splitlines():
        parts = line.split()
        if len(parts) == 2 and re.fullmatch(r"[0-9a-f]{64}", parts[0]):
            sums[parts[1].lstrip("*")] = parts[0]
    return sums


@dataclass(frozen=True)
class KiteImage:
    """A verified image file and what its header says."""

    data: bytes  #: The whole file: image header and application.
    board: str  #: The header's `board`, as the co-processor reports it in its `ready`.
    version: str  #: The header's firmware version.
    proto: tuple  #: The application's Bridle protocol `(major, minor)`.
    body_bytes: int  #: The application's length behind the header.


def _text(field):
    return field.split(b"\0", 1)[0].decode("ascii", errors="replace")


def read_image(data, environment):
    """Check @p data as the image of board @p environment and return it as a KiteImage.

    Checks the magic, the header version, the length against the file, the SHA-256 of the application against the
    header's, and the header's `board` against the configured board. The loader checks the board again, and the hub
    its own radio's board at update time; this is the check that catches a wrong YAML before a build.
    """
    wanted = board_name(environment)
    if len(data) < IMAGE_HEADER_BYTES or data[:4] != IMAGE_MAGIC:
        raise KiteFirmwareError("the file is not a Bridle firmware image (no image header)")
    if data[_OFFSET_VERSION] != IMAGE_HEADER_VERSION:
        raise KiteFirmwareError(f"the image header has version {data[_OFFSET_VERSION]}, this build reads {IMAGE_HEADER_VERSION}")
    body_bytes = int.from_bytes(data[_OFFSET_LENGTH:_OFFSET_HASH], "little")
    if body_bytes == 0 or len(data) != IMAGE_HEADER_BYTES + body_bytes:
        raise KiteFirmwareError("the image is truncated or its header names another length")
    if hashlib.sha256(data[IMAGE_HEADER_BYTES:]).digest() != data[_OFFSET_HASH:_OFFSET_BOARD]:
        raise KiteFirmwareError("the image's SHA-256 does not match its header")
    board = _text(data[_OFFSET_BOARD:_OFFSET_FW_VERSION])
    if board != wanted:
        raise KiteFirmwareError(f"the image is for board {board}, the configured board {environment} needs {wanted}")
    return KiteImage(
        data,
        board,
        _text(data[_OFFSET_FW_VERSION : _OFFSET_FW_VERSION + _TEXT_BYTES]),
        (data[_OFFSET_PROTO], data[_OFFSET_PROTO + 1]),
        body_bytes,
    )


def fetch_release_image(tag, environment, fetch):
    """Download the release's image for @p environment, verify it against the release's SHA256SUMS and the header.

    @param fetch `fetch(url, expected_hash=None) -> bytes` (firmware_fetch.cached_http_fetch() with sha256).
    """
    name = image_name(tag, environment)
    sums = parse_sums(fetch(asset_url(tag, "SHA256SUMS")).decode("utf-8", errors="replace"))
    if name not in sums:
        raise KiteFirmwareError(f"the release {tag} has no {name} in its SHA256SUMS: check the board")
    data = fetch(asset_url(tag, name), sums[name])
    if hashlib.sha256(data).hexdigest() != sums[name]:
        raise KiteFirmwareError(f"{name} does not match the SHA-256 the release publishes")
    return read_image(data, environment)


def render_header(image):
    """The C++ header that carries @p image: the whole file as bytes, in flash, and the version its header states.

    The version is rendered here, where the header was read, so the hub compares it with the co-processor's without
    reading the image format itself.
    """
    values = [f"0x{b:02X}" for b in image.data]
    lines = ["    " + ", ".join(values[i : i + 16]) + "," for i in range(0, len(values), 16)]
    return "\n".join(
        [
            "#pragma once",
            "// Auto-generated by the home_io_control coprocessor_firmware_update build step. Do not edit.",
            "#include <cstddef>",
            "#include <cstdint>",
            "",
            "inline const uint8_t COPROCESSOR_FIRMWARE_IMAGE[] = {",
            *lines,
            "};",
            f"inline constexpr size_t COPROCESSOR_FIRMWARE_IMAGE_SIZE = {len(image.data)};",
            f"inline constexpr const char *COPROCESSOR_FIRMWARE_IMAGE_VERSION = {cpp_string_escape(image.version)};",
            "",
        ]
    )
