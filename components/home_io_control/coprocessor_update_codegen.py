## @file
## @brief The `coprocessor_firmware_update:` block: fetch or read the Kite image, check and carry it, add the entities.
## @ingroup hioc_codegen
##
## The block's presence is the build flag (as for the LR1121 update): the image of the configured board is fetched from
## a Kite release (tag, verified against its SHA256SUMS) or read from a local file, checked against the board, written
## as a header and embedded. The update button and the firmware text sensor are created from it.

import hashlib
import logging

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import button as button_component
from esphome.components import text_sensor as text_sensor_component
from esphome.const import CONF_ID, CONF_NAME, ENTITY_CATEGORY_CONFIG, ENTITY_CATEGORY_DIAGNOSTIC
from esphome.core import CORE
from esphome.helpers import write_file_if_changed

from . import firmware_fetch, kite_firmware
from .generated_entities import create_generated_entity, declare_generated_entity
from .hub_names import (
    CONF_BOARD,
    CONF_COPROCESSOR_FIRMWARE_SENSOR_ID,
    CONF_COPROCESSOR_FIRMWARE_UPDATE,
    CONF_COPROCESSOR_FIRMWARE_UPDATE_BUTTON_ID,
    CONF_FILE,
    CONF_RADIO_TYPE,
    CONF_RELEASE,
    IOHomeCoprocessorFirmwareTextSensor,
    IOHomeCoprocessorFirmwareUpdateButton,
)

_LOGGER = logging.getLogger(__name__)


def validate_kite_board(value):
    """A Kite board: one of the PlatformIO environments of Kite's release."""
    value = cv.string_strict(value)
    try:
        kite_firmware.board_name(value)
    except kite_firmware.KiteFirmwareError as err:
        raise cv.Invalid(str(err)) from err
    return value


def validate_kite_release(value):
    """A Kite release tag (`vX.Y.Z`)."""
    value = cv.string_strict(value)
    try:
        return kite_firmware.validate_tag(value)
    except kite_firmware.KiteFirmwareError as err:
        raise cv.Invalid(str(err)) from err


def _validate_one_source(config):
    """Exactly one of `release:` and `file:`."""
    if (CONF_RELEASE in config) == (CONF_FILE in config):
        raise cv.Invalid(f"{CONF_COPROCESSOR_FIRMWARE_UPDATE}: set exactly one of {CONF_RELEASE} and {CONF_FILE}")
    return config


COPROCESSOR_FIRMWARE_UPDATE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_BOARD): validate_kite_board,
            cv.Optional(CONF_RELEASE): validate_kite_release,
            cv.Optional(CONF_FILE): cv.file_,
        }
    ),
    _validate_one_source,
)


def validate_coprocessor_firmware_update(config):
    """Reject a block on a hub whose radio is no Bridle co-processor, and declare the entity IDs (declare_generated_entity)."""
    if CONF_COPROCESSOR_FIRMWARE_UPDATE not in config:
        return config
    if config[CONF_RADIO_TYPE] != "bridle":
        raise cv.Invalid(f"{CONF_COPROCESSOR_FIRMWARE_UPDATE} updates a Bridle co-processor: it needs radio_type: bridle")
    parent_id = config[CONF_ID]
    base = parent_id.id if parent_id.id else "home_io_control"
    declare_generated_entity(
        config,
        CONF_COPROCESSOR_FIRMWARE_UPDATE_BUTTON_ID,
        f"{base}_coprocessor_firmware_update_button",
        IOHomeCoprocessorFirmwareUpdateButton,
    )
    declare_generated_entity(
        config, CONF_COPROCESSOR_FIRMWARE_SENSOR_ID, f"{base}_coprocessor_firmware_sensor", IOHomeCoprocessorFirmwareTextSensor
    )
    return config


def load_coprocessor_image(block, cache_dir):
    """The verified KiteImage the block names: a release (fetched, cached) or a local file."""
    environment = block[CONF_BOARD]
    if CONF_FILE in block:
        with open(block[CONF_FILE], "rb") as handle:
            return kite_firmware.check_protocol(kite_firmware.read_image(handle.read(), environment))
    fetch = firmware_fetch.cached_http_fetch(
        cache_dir, hash_name="sha256", error=kite_firmware.KiteFirmwareError, not_found=kite_firmware.asset_not_found
    )
    return kite_firmware.check_protocol(kite_firmware.fetch_release_image(block[CONF_RELEASE], environment, fetch))


async def create_coprocessor_firmware_update(config, var):
    """Load the image, write its header, set the build flag and create the button and the text sensor."""
    block = config[CONF_COPROCESSOR_FIRMWARE_UPDATE]
    try:
        image = load_coprocessor_image(block, CORE.data_dir / "coprocessor_firmware_cache")
    except (kite_firmware.KiteFirmwareError, OSError) as err:
        raise cv.Invalid(f"{CONF_COPROCESSOR_FIRMWARE_UPDATE}: {err}") from err
    _LOGGER.info(
        "co-processor firmware update: carrying Kite %s for %s (sha256 %s)",
        image.version,
        block[CONF_BOARD],
        hashlib.sha256(image.data).hexdigest()[:12],
    )
    write_file_if_changed(CORE.relative_src_path("coprocessor_firmware_image.h"), kite_firmware.render_header(image))
    cg.add_define("IOHOME_COPROCESSOR_FIRMWARE_UPDATE")
    await create_generated_entity(
        config,
        CONF_COPROCESSOR_FIRMWARE_UPDATE_BUTTON_ID,
        var,
        schema=button_component.button_schema(IOHomeCoprocessorFirmwareUpdateButton, entity_category=ENTITY_CATEGORY_CONFIG),
        new_entity=button_component.new_button,
        values={CONF_NAME: "Update Co-processor Firmware"},
    )
    await create_generated_entity(
        config,
        CONF_COPROCESSOR_FIRMWARE_SENSOR_ID,
        var,
        schema=text_sensor_component.text_sensor_schema(
            IOHomeCoprocessorFirmwareTextSensor, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ),
        new_entity=text_sensor_component.new_text_sensor,
        values={CONF_NAME: "Co-processor Firmware"},
    )
