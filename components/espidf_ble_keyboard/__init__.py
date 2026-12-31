import gzip
import logging
import re
from pathlib import Path

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components import binary_sensor, button, remote_base, sensor, text, text_sensor
from esphome.const import CONF_ID, KEY_CORE, KEY_FRAMEWORK_VERSION
from esphome.core import CORE, EsphomeError, HexInt, MACAddress
from esphome.coroutine import coroutine_with_priority
from esphome import automation, pins

_LOGGER = logging.getLogger(__name__)

DEPENDENCIES = ["esp32"]
# text_sensor is auto-loaded because espidf_ble_keyboard.h includes its header
# unconditionally (like sensor/binary_sensor) — without it, a config that never
# declares a text_sensor fails to compile on the missing include.
AUTO_LOAD = ["sensor", "binary_sensor", "button", "text", "text_sensor"]

# Define configuration keys
CONF_DEVICE_NAME = "device_name"
CONF_KEY_DELAY_MS = "key_delay_ms"
CONF_MAX_KEY_HOLD_MS = "max_key_hold_ms"
CONF_PASSKEY = "passkey"
CONF_PASSKEY_MODE = "passkey_mode"
CONF_WEB_CONTROL = "web_control"
CONF_WEB_HOST_CHECK = "web_host_check"
CONF_WEB_ALLOWED_HOSTS = "web_allowed_hosts"
CONF_WEB_ALLOW_FRAMING = "web_allow_framing"
CONF_WEB_PAGE_DATA_ID = "web_page_data_id"
CONF_API_SERVICES = "api_services"
CONF_HA_ACTION = "ha_action"
CONF_HOST_SLOTS = "host_slots"
CONF_MOUSE_SENSITIVITY = "mouse_sensitivity"
CONF_MOUSE_ACCEL = "mouse_acceleration"
CONF_MOUSE_MAX_SPEED = "mouse_max_speed"
CONF_SCROLL_SENSITIVITY = "scroll_sensitivity"
CONF_SCREEN_WIDTH = "screen_width"
CONF_SCREEN_HEIGHT = "screen_height"
CONF_MOUSE_GOTO_SCALE = "mouse_goto_scale"
CONF_MOUSE_GOTO_SCALE_X = "mouse_goto_scale_x"
CONF_MOUSE_GOTO_SCALE_Y = "mouse_goto_scale_y"
CONF_MONITORS = "monitors"
CONF_WIDTH = "width"
CONF_HEIGHT = "height"
CONF_X = "x"
CONF_Y = "y"
CONF_NAME = "name"
CONF_PRIMARY = "primary"
CONF_HOSTS = "hosts"
CONF_SLOT = "slot"
CONF_CUSTOM_TEXT_ID = "custom_text_id"
CONF_SOURCES = "sources"
CONF_KEY = "key"
CONF_UNIT = "unit"
CONF_DECIMALS = "decimals"
# The entity kinds a source may name. Spelled out rather than reusing
# esphome.const, because these are the YAML keys inside a sources entry and
# they have to match the platform names a user already knows.
CONF_SRC_SENSOR = "sensor"
CONF_SRC_TEXT_SENSOR = "text_sensor"
CONF_SRC_TEXT = "text"
CONF_SRC_BINARY_SENSOR = "binary_sensor"
CONF_EXPOSE_BUTTONS = "expose_buttons"
CONF_HIDE_BUTTONS = "hide_buttons"
CONF_KEYBOARD_LAYOUT = "keyboard_layout"
CONF_LAYOUT = "layout"
CONF_ACTIONS = "actions"
CONF_BATTERY_LEVEL = "battery_level"
CONF_PRESENCE_SCAN = "presence_scan"
CONF_BLUETOOTH_LOGS = "bluetooth_logs"
CONF_RELEASE_CLASSIC_BT_MEMORY = "release_classic_bt_memory"
CONF_IR_TRANSMITTER = "ir_transmitter"
CONF_IR_RECEIVER = "ir_receiver"
CONF_IR_CARRIER_FREQUENCY = "ir_carrier_frequency"
CONF_PC_HELPER = "pc_helper"
CONF_PORT = "port"
# Turning a TV on (wake_packets.cpp): the Bluetooth advert it waits for in standby,
# and the listener that finds out which one that is.
CONF_WAKE_PACKETS = "wake_packets"
CONF_WAKE_LISTEN = "wake_listen"
# Pairing with a TV's remote to log what its buttons send (remote_learn.cpp).
CONF_REMOTE_LEARN = "remote_learn"
CONF_PACKET = "packet"
CONF_REMOTE_ADDRESS = "remote_address"
CONF_REMOTE_ADDRESS_TYPE = "remote_address_type"
CONF_DURATION = "duration"
CONF_INTERVAL = "interval"
MAX_WAKE_PACKETS = 16
# On a host: the report its own remote sends its buttons in, for remote:<bytes>
# (remote_codes.cpp).
CONF_REMOTE_CODES = "remote_codes"
# And who the keyboard tells that host it is, for a TV that takes them from its own remote alone.
CONF_REMOTE_IDENTITY = "remote_identity"
# A host slot that is the chip's USB port instead of a Bluetooth host
# (usb_hid.cpp), and what the port shows the PC it is plugged into.
CONF_USB = "usb"
CONF_USB_VBUS_PIN = "usb_vbus_pin"
USB_MODES = ("keyboard", "mouse", "all")
# The esp_tinyusb release ESPHome's own tinyusb component pins.
ESP_TINYUSB_REF = "2.2.1"
# ESPHome components that drive the same USB port.
USB_PORT_COMPONENTS = ("tinyusb", "tinyusb_keyboard", "usb_cdc_acm", "usb_host", "usb_audio")
# How much of Bluedroid's own logging is built in: its BT_… lines, not this
# component's. Each message is text in flash plus a call where it is printed.
BLUETOOTH_LOGS = ("warnings", "errors", "none")
# Every layer Bluedroid keeps a trace level for. The classic-Bluetooth ones have
# no code in this build; they are listed so the setting means what it says.
BT_LOG_LAYERS = (
    "HCI", "BTM", "L2CAP", "RFCOMM", "SDP", "GAP", "BNEP", "PAN", "A2D", "AVDT",
    "AVCT", "AVRC", "MCA", "HID", "APPL", "GATT", "SMP", "BTIF", "BTC", "OSI",
    "BLUFI",
)
CONF_PEERS = "peers"
CONF_URL = "url"
CONF_USERNAME = "username"
CONF_PASSWORD = "password"
MAX_PEERS = 4
# Keep in sync with EspidfBleKeyboard::MAX_OVERRIDES
MAX_OVERRIDES_PER_HOST = 48
PASSKEY_MODE_LEGACY = "legacy"
PASSKEY_MODE_SECURE_CONNECTIONS = "secure_connections"
CONF_APPEARANCE = "appearance"
CONF_ADVERTISE = "advertise"
# What a host slot calls itself in its advertising — Bluetooth appearance
# values. Keep "keyboard" in sync with APPEARANCE_KEYBOARD in the header.
# "audio" is the earbud code (0x0941): Android files it as an audio device,
# which is all a Galaxy Watch's Bluetooth menu will list.
APPEARANCES = {
    "keyboard": 0x03C1,
    "audio": 0x0941,
}

# To add a layout: register it in keyboard_layouts.cpp, add its id JS rows in
# web_control.cpp, then append the id here.
SUPPORTED_LAYOUTS = ["us", "uk", "de", "be"]

# How a host gets a character its layout has no key for. Keep the numbers in
# sync with UNICODE_FOLD/_WINDOWS/_LINUX in the header.
CONF_UNICODE_INPUT = "unicode_input"
UNICODE_INPUTS = {
    "fold": 0,      # its plain equivalent: ’ → ', — → -, é → e
    "windows": 1,   # Alt + numpad code, for everything in Windows-1252
    "linux": 2,     # Ctrl+Shift+U + hex, any character, in IBus desktops
}

espidf_ble_keyboard_ns = cg.esphome_ns.namespace("espidf_ble_keyboard")
EspidfBleKeyboard = espidf_ble_keyboard_ns.class_("EspidfBleKeyboard", cg.Component)
RssiAboveTrigger = espidf_ble_keyboard_ns.class_("RssiAboveTrigger", automation.Trigger.template(cg.int_))
RssiBelowTrigger = espidf_ble_keyboard_ns.class_("RssiBelowTrigger", automation.Trigger.template(cg.int_))
ConnectTrigger = espidf_ble_keyboard_ns.class_(
    "ConnectTrigger", automation.Trigger.template(cg.int_, cg.std_string))
DisconnectTrigger = espidf_ble_keyboard_ns.class_("DisconnectTrigger", automation.Trigger.template(cg.int_))
HostSwitchTrigger = espidf_ble_keyboard_ns.class_(
    "HostSwitchTrigger", automation.Trigger.template(cg.int_, cg.int_))
PairRefusedTrigger = espidf_ble_keyboard_ns.class_(
    "PairRefusedTrigger", automation.Trigger.template(cg.std_string))

CONF_ON_RSSI_ABOVE = "on_rssi_above"
CONF_ON_RSSI_BELOW = "on_rssi_below"
CONF_ON_CONNECT = "on_connect"
CONF_ON_DISCONNECT = "on_disconnect"
CONF_ON_HOST_SWITCH = "on_host_switch"
CONF_ON_PAIR_REFUSED = "on_pair_refused"
CONF_THRESHOLD = "threshold"

# Press-and-hold actions. A `button` entity can't drive these — it has a press
# and no release — so they are meant for a binary_sensor's on_press/on_release,
# which is what a physical push-to-talk key needs.
KeyHoldAction = espidf_ble_keyboard_ns.class_("KeyHoldAction", automation.Action)
HoldActionAction = espidf_ble_keyboard_ns.class_("HoldActionAction", automation.Action)
RunActionAction = espidf_ble_keyboard_ns.class_("RunActionAction", automation.Action)
KeyReleaseAction = espidf_ble_keyboard_ns.class_("KeyReleaseAction", automation.Action)
SetBatteryLevelAction = espidf_ble_keyboard_ns.class_("SetBatteryLevelAction", automation.Action)

CONF_MODIFIER = "modifier"
CONF_KEY = "key"
CONF_ACTION = "action"
CONF_LEVEL = "level"


@automation.register_action(
    "espidf_ble_keyboard.key_hold",
    KeyHoldAction,
    cv.Schema({
        cv.GenerateID(): cv.use_id(EspidfBleKeyboard),
        cv.Optional(CONF_MODIFIER, default=0): cv.templatable(cv.hex_uint8_t),
        cv.Optional(CONF_KEY, default=0): cv.templatable(cv.hex_uint8_t),
    }),
    # All three send their HID report and return — nothing is deferred to a
    # callback, timer or loop(), so play_next_() runs before play() returns.
    synchronous=True,
)
async def key_hold_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    cg.add(var.set_modifier(await cg.templatable(config[CONF_MODIFIER], args, cg.uint8)))
    cg.add(var.set_key(await cg.templatable(config[CONF_KEY], args, cg.uint8)))
    return var


@automation.register_action(
    "espidf_ble_keyboard.hold_action",
    HoldActionAction,
    cv.Schema({
        cv.GenerateID(): cv.use_id(EspidfBleKeyboard),
        cv.Required(CONF_ACTION): cv.templatable(cv.string_strict),
    }),
    synchronous=True,
)
async def hold_action_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    cg.add(var.set_action(await cg.templatable(config[CONF_ACTION], args, cg.std_string)))
    return var


# The no-lambda twin of execute_action(): any trigger can run an action string,
# including `macro:<name>` and multi-step sequences.
@automation.register_action(
    "espidf_ble_keyboard.run_action",
    RunActionAction,
    cv.Schema({
        cv.GenerateID(): cv.use_id(EspidfBleKeyboard),
        cv.Required(CONF_ACTION): cv.templatable(cv.string_strict),
    }),
    synchronous=True,
)
async def run_action_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    cg.add(var.set_action(await cg.templatable(config[CONF_ACTION], args, cg.std_string)))
    return var


@automation.register_action(
    "espidf_ble_keyboard.key_release",
    KeyReleaseAction,
    cv.Schema({cv.GenerateID(): cv.use_id(EspidfBleKeyboard)}),
    synchronous=True,
)
async def key_release_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(action_id, template_arg, parent)


@automation.register_action(
    "espidf_ble_keyboard.set_battery_level",
    SetBatteryLevelAction,
    cv.Schema({
        cv.GenerateID(): cv.use_id(EspidfBleKeyboard),
        cv.Required(CONF_LEVEL): cv.templatable(cv.int_range(min=0, max=100)),
    }),
    synchronous=True,
)
async def set_battery_level_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    cg.add(var.set_level(await cg.templatable(config[CONF_LEVEL], args, cg.uint8)))
    return var


def _web_control_schema(config):
    """When web_control is true, require web_server_base and claim its sockets."""
    if config.get(CONF_WEB_CONTROL):
        from esphome.components import web_server_base
        from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID
        config = cv.Schema({
            cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(
                web_server_base.WebServerBase
            ),
        }, extra=cv.ALLOW_EXTRA)(config)
        # Claim the sockets the control page actually needs. ESP-IDF sizes its
        # socket pool from what components declare here, and web_server declares
        # nothing — so the pool stayed at the default 10 no matter how heavy the
        # page was. Loading this one opens several connections at once, and every
        # reply carries Connection: close, so each finished request leaves a
        # socket in TIME_WAIT while the next ones are still arriving. Run out and
        # the server refuses the connection, which the log shows as
        # "httpd_accept_conn: error in accept (23)" and the browser shows as a
        # page that crawls or stalls until it retries.
        #
        # Six is the number a browser will open to one host at a time. A value
        # set in the user's own sdkconfig_options still wins over this.
        try:
            from esphome.components import socket
            socket.consume_sockets(6, "espidf_ble_keyboard web_control")(config)
            # Requests to linked keyboards go out one at a time, from one task.
            if config.get(CONF_PEERS):
                socket.consume_sockets(1, "espidf_ble_keyboard peers")(config)
        except (ImportError, AttributeError):
            # ESPHome without the socket-accounting API. Nothing to declare to,
            # and the build is no worse off than it was before.
            pass
    elif config.get(CONF_PEERS):
        raise cv.Invalid(
            f"'{CONF_PEERS}' needs '{CONF_WEB_CONTROL}: true' — linked keyboards are "
            "driven from this keyboard's web page"
        )
    return config


# Absolute-pointer monitor region (virtual-desktop pixels)
MONITOR_SCHEMA = cv.Schema({
    cv.Optional(CONF_NAME): cv.string,
    cv.Required(CONF_X): cv.int_,
    cv.Required(CONF_Y): cv.int_,
    cv.Required(CONF_WIDTH): cv.int_range(min=1),
    cv.Required(CONF_HEIGHT): cv.int_range(min=1),
    # Mark the Windows primary monitor (its top-left = Windows 0,0). Lets the web
    # Position Finder emit mouse_goto values; only one should be primary.
    cv.Optional(CONF_PRIMARY, default=False): cv.boolean,
})

def _validate_override_names(value):
    """Validate the keys of a per-host `actions:` mapping.

    Checked here rather than as a key validator, because voluptuous discards a
    failing key validator's message and reports a bare "invalid option" instead.

    Only *named* actions can be remapped (parametric forms like `combo:` or
    `consumer:` are dispatched before the override lookup), and the name is
    stored in a `name=action` NVS record — so the separators are rejected here,
    matching EspidfBleKeyboard::valid_override_name() on the C++ side."""
    for name in value:
        if len(name) > 31:
            raise cv.Invalid(f"Action name '{name}' is too long (max 31 characters)")
        for ch in "=| \t\r\n":
            if ch in name:
                raise cv.Invalid(
                    f"Invalid action name '{name}': must not contain '=', '|' or whitespace. "
                    "Only named actions can be overridden (e.g. record, play_pause, stop); "
                    "see the Action Types table in the README."
                )
    return value


def _appearance(value):
    """A name from APPEARANCES, or any 16-bit appearance number."""
    if isinstance(value, str) and value.strip().lower() in APPEARANCES:
        return HexInt(APPEARANCES[value.strip().lower()])
    try:
        return cv.hex_uint16_t(value)
    except cv.Invalid as err:
        raise cv.Invalid(
            f"Expected one of {', '.join(APPEARANCES)}, or a Bluetooth appearance "
            "number from 0 to 0xFFFF"
        ) from err


# ── A TV remote's own codes ──────────────────────────────────────────────────
# Some TV remotes send their buttons as numbers of the maker's own, in a report no keyboard
# has. A host with remote_codes: is told of that report in place of the absolute mouse's,
# and remote:<bytes> sends it.
# Both also in hid_report.h: as long as the absolute mouse's part of the keyboard's
# description, and what one Bluetooth notification is sure to hold.
REMOTE_CODES_LEN = 54
REMOTE_REPORT_LEN = 20


def _remote_report(description):
    """The number and the size in bytes of the report a description is of (USB's "Device
    Class Definition for HID 1.11", 6.2.2)."""
    at = depth = size = count = bits = 0
    ids = set()
    given = set()  # what it sets, or else would take over from the keyboard's own reports
    needs = {0x04: "usage page (05 or 06)"}
    field = {
        0x84: "report number (85)",
        0x14: "logical minimum (15)",
        0x24: "logical maximum (25 or 26)",
        0x74: "report size (75)",
        0x94: "report count (95)",
    }
    while at < len(description):
        item = description[at]
        end = at + 1 + (0, 1, 2, 4)[item & 3]
        value = int.from_bytes(description[at + 1 : end], "little")
        kind = item & 0xFC
        given.add(kind)
        if kind in (0xA4, 0xB4):
            raise cv.Invalid(f"The description can't have {item:02X}, which is about what comes before or after it")
        if kind in (0xA0, 0x80):
            missing = [what for tag, what in (needs if kind == 0xA0 else field).items() if tag not in given]
            if missing:
                raise cv.Invalid(f"The description has to set its {' and '.join(missing)} before {item:02X}")
        if kind == 0xA0:
            depth += 1
        elif kind == 0xC0:
            depth -= 1
        elif kind == 0x74:
            size = value
        elif kind == 0x94:
            count = value
        elif kind == 0x84:
            ids.add(value)
        elif kind == 0x80:
            bits += size * count
        at = end
        if kind == 0xC0 and depth <= 0:
            break
    if at != len(description) or depth != 0 or not description or description[-1] != 0xC0:
        raise cv.Invalid(
            "The description is cut short or mistyped: it has to be one collection, A1 to C0, with "
            "its usage page in front"
        )
    if len(ids) != 1:
        raise cv.Invalid(f"The description has to be of one report with a number, 85 and the number, and has {len(ids)}")
    number = ids.pop()
    if not 5 <= number <= 255:
        raise cv.Invalid(f"The description is of report {number}, a number this keyboard uses itself")
    if bits % 8 or not 1 <= bits // 8 <= REMOTE_REPORT_LEN:
        raise cv.Invalid(f"The report has {bits} bits, and has to have 1 to {REMOTE_REPORT_LEN} whole bytes")
    return number, bits // 8


def _remote_codes_parts(text):
    """What remote_codes: comes to: the description, the number of its report, the size of
    that, and what is sent as a button is let go, where it isn't zeros."""
    description, release = [], None
    for word, found in _hex_words(text):
        if word == "release" and release is None:
            release = []
        elif found is None:
            raise cv.Invalid(
                f"'{word}' isn't a byte. {CONF_REMOTE_CODES}: takes what remote:learn logs: the bytes that "
                "describe the remote's report, in hex, then release and the ones it sends as a button is let go"
            )
        else:
            (description if release is None else release).extend(found)
    number, size = _remote_report(description)
    if len(description) > REMOTE_CODES_LEN:
        raise cv.Invalid(f"The description can have up to {REMOTE_CODES_LEN} bytes, and has {len(description)}")
    if len(release or ()) > size:
        raise cv.Invalid(f"The report has {size} bytes, and there are {len(release)} after release")
    return description, number, size, release or []


def _remote_codes(value):
    value = cv.string_strict(value)
    _remote_codes_parts(value)
    return value


# ── A host slot that says it is a TV's remote ────────────────────────────────
# A TV can know its remote by what every Bluetooth device says about itself: its name, who
# made it and the advert it calls with. A host with remote_identity: is told the remote's in
# place of the keyboard's own.
REMOTE_NAME_LEN = 29  # what fits the answer to a scan


def _remote_identity_parts(text):
    """What remote_identity: comes to: the name, who made it (its PnP ID) and the advert.
    Empty where the last two were left out, and the keyboard's own are used."""
    name, *rest = (part.strip() for part in text.split("|"))
    if len(rest) > 2:
        raise cv.Invalid(
            f"{CONF_REMOTE_IDENTITY}: takes what remote:learn logs: the remote's name, who made it and "
            "the advert it calls with, with a | between them"
        )
    size = len(name.encode("utf-8"))
    if not 1 <= size <= REMOTE_NAME_LEN:
        raise cv.Invalid(f"The remote's name can have 1 to {REMOTE_NAME_LEN} bytes, and has {size}")
    ids, advert = [], []
    for part, into in zip(rest, (ids, advert)):
        for word, found in _hex_words(part) if part else ():
            if found is None:
                raise cv.Invalid(f"'{word}' isn't a byte. After the name, {CONF_REMOTE_IDENTITY}: takes bytes in hex")
            into.extend(found)
    if ids and (len(ids) != 7 or ids[0] not in (1, 2)):
        raise cv.Invalid(
            "Who made the remote is 7 bytes, the first of them 01 or 02, such as 01 34 12 01 00 01 00"
        )
    if len(advert) > WAKE_PACKET_LEN:
        raise cv.Invalid(f"An advert holds up to {WAKE_PACKET_LEN} bytes, and this one has {len(advert)}")
    if advert:
        _advert_fields(advert, "advert")
    return name, ids, advert


def _remote_identity(value):
    value = cv.string_strict(value)
    _remote_identity_parts(value)
    return value


HOST_SCHEMA = cv.Schema({
    cv.Required(CONF_SLOT): cv.int_range(min=0, max=9),
    # What the host bar, the cards' switcher and an LCD panel call this host,
    # ahead of its switch_host button's name. 120 like the button names it
    # stands in for.
    cv.Optional(CONF_NAME): cv.All(cv.string, cv.Length(min=1, max=120)),
    cv.Optional(CONF_PASSKEY): cv.int_range(min=0, max=999999),
    cv.Optional(CONF_PASSKEY_MODE, default=PASSKEY_MODE_LEGACY): cv.one_of(
        PASSKEY_MODE_LEGACY,
        PASSKEY_MODE_SECURE_CONNECTIONS,
        lower=True,
    ),
    cv.Optional(CONF_LAYOUT): cv.one_of(*SUPPORTED_LAYOUTS, lower=True),
    # Typing on this host: its own pace, and how it gets characters its layout
    # lacks. Unset, the top-level values apply. Host Actions can change both on
    # the device, and what is saved there wins.
    cv.Optional(CONF_KEY_DELAY_MS): cv.int_range(min=2, max=10000),
    cv.Optional(CONF_UNICODE_INPUT): cv.one_of(*UNICODE_INPUTS, lower=True),
    # What this slot advertises itself as. Only the advertisement changes: a
    # watch whose Bluetooth menu lists nothing but audio devices finds an
    # "audio" slot, and once paired uses it as a keyboard, mouse and remote.
    cv.Optional(CONF_APPEARANCE): _appearance,
    # The report this TV's own remote sends its buttons in, as remote:learn logs it, for
    # remote:<bytes>. It takes the absolute mouse's place on this host.
    cv.Optional(CONF_REMOTE_CODES): _remote_codes,
    # Who this host takes the keyboard for, as remote:learn logs it: its TV's own remote. For
    # a TV that ignores remote:<bytes> from anything else. It pairs without a passkey.
    cv.Optional(CONF_REMOTE_IDENTITY): _remote_identity,
    # False: the slot never advertises, a remote page with no radio behind it.
    # Host Actions' tick and the advertise: verb override it; a reflash that
    # changes it drops that override.
    cv.Optional(CONF_ADVERTISE): cv.boolean,
    # This slot is the ESP32-S3's USB port, plugged into the host with a cable:
    # what the PC sees is a keyboard (media keys and power/sleep with it), a
    # mouse, or all of them. _usb_host has the rules.
    cv.Optional(CONF_USB): cv.one_of(*USB_MODES, lower=True),
    # This host's own desktop, used in place of the top-level monitors and screen
    # size while it is the active host: for a computer laid out unlike the rest.
    # A size left out is where its monitors reach (_host_screen).
    cv.Optional(CONF_MONITORS): cv.ensure_list(MONITOR_SCHEMA),
    cv.Optional(CONF_SCREEN_WIDTH): cv.int_range(min=1, max=32767),
    cv.Optional(CONF_SCREEN_HEIGHT): cv.int_range(min=1, max=32767),
    # Remap named actions for this host, e.g. record: "combo:0x0C:0x15" so a
    # Windows slot drives Game Bar while a TV slot keeps HID Record.
    cv.Optional(CONF_ACTIONS): cv.All(
        cv.Schema({cv.string: cv.All(cv.string, cv.Length(min=1, max=255))}),
        _validate_override_names,
        # Without this the C++ side would silently drop the extras
        cv.Length(
            max=MAX_OVERRIDES_PER_HOST,
            msg=f"At most {MAX_OVERRIDES_PER_HOST} action overrides per host slot",
        ),
    ),
})


def _host_identity(host):
    """A TV pairs with its remote without a passkey: a remote can neither show nor take one."""
    if CONF_REMOTE_IDENTITY in host and CONF_PASSKEY in host:
        raise cv.Invalid(
            f"A host with {CONF_REMOTE_IDENTITY}: pairs the way a remote does, without a passkey, so "
            f"take its {CONF_PASSKEY}: out",
            path=[CONF_PASSKEY],
        )
    return host


def _host_screen(host):
    """A host's own desktop: monitors, screen_width and screen_height in its hosts:
    entry. A size left out is where its monitors reach, so the monitors alone are
    enough. They count from the top-left of the host's whole desktop, as the
    Position Finder draws it, and primary: true marks where Windows' 0,0 is."""
    if not any(key in host for key in (CONF_MONITORS, CONF_SCREEN_WIDTH, CONF_SCREEN_HEIGHT)):
        return host
    mons = host.get(CONF_MONITORS, [])
    if sum(1 for mon in mons if mon[CONF_PRIMARY]) > 1:
        raise cv.Invalid(
            "Only one of a host's monitors can be primary: true, the one Windows has "
            "as its main display",
            path=[CONF_MONITORS],
        )
    shift = [
        f"{-low} to every {axis}"
        for axis, low in (
            ("x", min((mon[CONF_X] for mon in mons), default=0)),
            ("y", min((mon[CONF_Y] for mon in mons), default=0)),
        )
        if low < 0
    ]
    if shift:
        raise cv.Invalid(
            "A host's monitors count from the top-left of its whole desktop, so x and y "
            f"can't be negative: add {' and '.join(shift)}. primary: true marks where "
            "Windows' 0,0 is",
            path=[CONF_MONITORS],
        )
    for key, reach, way in (
        (CONF_SCREEN_WIDTH, max((mon[CONF_X] + mon[CONF_WIDTH] for mon in mons), default=0), "across"),
        (CONF_SCREEN_HEIGHT, max((mon[CONF_Y] + mon[CONF_HEIGHT] for mon in mons), default=0), "down"),
    ):
        if key in host:
            continue
        if reach == 0:
            raise cv.Invalid(
                f"Give this host monitors:, or both {CONF_SCREEN_WIDTH} and {CONF_SCREEN_HEIGHT}"
            )
        if reach > 32767:
            raise cv.Invalid(
                f"This host's monitors reach {reach} pixels {way}, past the 32767 the "
                "absolute pointer can address",
                path=[CONF_MONITORS],
            )
        host[key] = reach
    return host

# ── LCD panel sources ────────────────────────────────────────────────────────
# What an ["lcd",…] section in a remote style is allowed to show. Declared here
# rather than discovered from the style, because the device stores a style as
# opaque JSON and never parses it — so this list is the only statement of which
# entities are worth formatting, and it is what bounds the /status payload and
# the 255-character Home Assistant state that carries them to the card.
MAX_SOURCES = 8
SOURCE_KIND_KEYS = (CONF_SRC_SENSOR, CONF_SRC_TEXT_SENSOR, CONF_SRC_TEXT,
                    CONF_SRC_BINARY_SENSOR)

def _source_key(value):
    """The name a style writes to show this value, so its spelling is fixed by
    what the style validator in the browser will accept."""
    value = cv.string_strict(value)
    if re.fullmatch(r"[a-z0-9_]{1,16}", value) is None:
        raise cv.Invalid(
            f"'{value}' cannot be a source key — use 1-16 characters of a-z, 0-9 or _. "
            "A style names the value with exactly this string."
        )
    return value


SOURCE_SCHEMA = cv.Schema({
    # The name a style uses for this value. Defaults to the entity's own id,
    # which is usually what you would have typed anyway.
    cv.Optional(CONF_KEY): _source_key,
    cv.Optional(CONF_SRC_SENSOR): cv.use_id(sensor.Sensor),
    cv.Optional(CONF_SRC_TEXT_SENSOR): cv.use_id(text_sensor.TextSensor),
    cv.Optional(CONF_SRC_TEXT): cv.use_id(text.Text),
    # Publishes the literal "on" / "off", which is the one rule `if:` and a
    # button's `lit:` token both test. Point it at a `homeassistant` platform
    # binary sensor to follow something Home Assistant knows.
    cv.Optional(CONF_SRC_BINARY_SENSOR): cv.use_id(binary_sensor.BinarySensor),
    # Both default to whatever the sensor itself declares, so "21.4 °C" needs
    # no format string anywhere.
    cv.Optional(CONF_UNIT): cv.string,
    cv.Optional(CONF_DECIMALS): cv.int_range(min=0, max=6),
})


def _validate_source(value):
    value = SOURCE_SCHEMA(value)
    named = [k for k in SOURCE_KIND_KEYS if k in value]
    if len(named) != 1:
        raise cv.Invalid(
            "A sources entry names exactly one of "
            f"{', '.join(repr(k) for k in SOURCE_KIND_KEYS)}."
        )
    if named[0] != CONF_SRC_SENSOR and (CONF_UNIT in value or CONF_DECIMALS in value):
        raise cv.Invalid(
            f"'{CONF_UNIT}' and '{CONF_DECIMALS}' only apply to a numeric '{CONF_SRC_SENSOR}'."
        )
    if CONF_KEY not in value:
        key = str(value[named[0]].id)
        try:
            key = _source_key(key)
        except cv.Invalid as err:
            raise cv.Invalid(
                f"'{key}' cannot be used as a source key by itself ({err}) — "
                f"give the entry its own '{CONF_KEY}:'."
            ) from err
        value = {**value, CONF_KEY: key}
    return value


# ── Linked keyboards ─────────────────────────────────────────────────────────
def _peer_name(value):
    """The name `peer:<name>:<action>` uses, and what the page labels it."""
    value = cv.string_strict(value)
    if re.fullmatch(r"[a-z0-9_]{1,15}", value) is None:
        raise cv.Invalid(
            f"'{value}' cannot be a peer name — use 1-15 characters of a-z, 0-9 or _"
        )
    return value


def _peer_url(value):
    """http://<IPv4 address or .local name>[:port] and nothing more. The device
    appends the API path itself; it speaks plain http, and finds a .local name
    over the mDNS it already runs — there is no DNS client in the build."""
    value = cv.string_strict(value).strip().rstrip("/")
    m = re.fullmatch(r"http://([A-Za-z0-9.\-]+)(?::(\d{1,5}))?", value)
    host = m.group(1).lower() if m else ""
    ipv4 = re.fullmatch(r"(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})", host)
    if (m is None
            or (ipv4 is not None and any(int(o) > 255 for o in ipv4.groups()))
            or (ipv4 is None and not re.fullmatch(r"[a-z0-9\-]+\.local", host))
            or (m.group(2) is not None and not 1 <= int(m.group(2)) <= 65535)):
        raise cv.Invalid(
            f"'{value}' is not a peer address — give http://<IP address>[:port] or "
            "http://<name>.local, with no path, e.g. http://192.168.1.36 (https is not supported)"
        )
    return value


# Masked in the dashboard and redacted from config dumps. ESPHome before
# 2026.6.0 has no cv.sensitive and only redacts by the field's name.
_sensitive = getattr(cv, "sensitive", lambda inner: inner)

# The PC Helper (pc_helper.cpp, docs/pc_helper.bat). The key signs every
# datagram, and sits in the .bat between single quotes: any printable ASCII but a
# space or a quote, so a base64 key fits. It sits there in plain text too, so it
# should be one made for this alone, not the API's encryption key.
PC_HELPER_SCHEMA = cv.Schema({
    cv.Required(CONF_KEY): _sensitive(cv.All(cv.string_strict, cv.Length(min=16, max=64))),
    cv.Optional(CONF_PORT, default=6123): cv.int_range(min=1024, max=65535),
})


# Keys everyone has: the .bat's placeholder, and the README's example from before
# it showed !secret. Either one lets anybody sign readings for this keyboard.
_PC_HELPER_PUBLIC_KEYS = ("paste-the-key-from-the-yaml", "Kq3uWv8xZ0mF2hJ7tY5pLs")


def _pc_helper_key_chars(config):
    """The key's characters (ESPHome has no regex validator), and the socket it needs."""
    comp = config.get(CONF_PC_HELPER)
    if comp and not re.fullmatch(r"[!#-&(-~]+", comp[CONF_KEY]):
        raise cv.Invalid("pc_helper: the key takes printable characters, without spaces or quotes",
                         [CONF_PC_HELPER, CONF_KEY])
    if comp and comp[CONF_KEY] in _PC_HELPER_PUBLIC_KEYS:
        raise cv.Invalid("pc_helper: that key is in the documentation, so anyone has it; make one of your own",
                         [CONF_PC_HELPER, CONF_KEY])
    if comp:
        # One UDP socket, open for as long as the keyboard runs.
        try:
            from esphome.components import socket
            socket.consume_sockets(1, "espidf_ble_keyboard pc_helper")(config)
        except (ImportError, AttributeError):
            pass
    return config

PEER_SCHEMA = cv.Schema({
    cv.Required(CONF_NAME): _peer_name,
    cv.Required(CONF_URL): _peer_url,
    # The other keyboard's web_server auth, when it has some.
    cv.Optional(CONF_USERNAME, default=""): cv.string,
    cv.Optional(CONF_PASSWORD, default=""): _sensitive(cv.string),
})


def _unique_peer_names(value):
    names = [p[CONF_NAME] for p in value]
    for name in names:
        if names.count(name) > 1:
            raise cv.Invalid(f"Two peers are called '{name}' — each needs its own name")
    return value


# ── Wake packets ─────────────────────────────────────────────────────────────
# A TV in standby turns on for one Bluetooth advert, and each make waits for its own. It
# is given as bytes in hex, as wake:listen logs it, with own where the address it is sent
# from goes, or own_reversed for its last byte first: only the firmware knows a slot's.
WAKE_PACKET_LEN = 31  # all a Bluetooth 4 advert holds


def _hex_words(text):
    """The words of bytes written in hex, each with the bytes it stands for, or None."""
    for word in re.split(r"[\s,:-]+", text.strip().lower()):
        digits = word.removeprefix("0x")
        is_hex = re.fullmatch(r"[0-9a-f]|([0-9a-f]{2})+", digits)
        yield word, bytes.fromhex(digits.zfill(2)) if is_hex else None


def _advert_fields(data, what):
    """What an advert's fields are and where each begins. Each is a length and then that many
    bytes, the first of which says what it is. A 0 where a length goes ends the advert, with
    nothing but zeros after it."""
    fields = []
    at = 0
    while at < len(data) and data[at]:
        if at + 1 + data[at] > len(data):
            raise cv.Invalid(
                f"The {what} is cut short or mistyped: byte {at + 1} says {data[at]} more follow "
                f"it, and {len(data) - at - 1} do"
            )
        fields.append((data[at + 1], at + 2, data[at] - 1))
        at += 1 + data[at]
    if at == 0 or any(byte != 0 for byte in data[at:]):
        raise cv.Invalid(f"The {what} is mistyped: byte {at + 1} has to be the length of the next field")
    return fields


def _wake_bytes(conf):
    """A wake_packets entry as the firmware takes it: the bytes, where the address it is
    sent from goes, and whether that is reversed. 0 stands for nowhere, since a packet's
    first byte is always a length."""
    remote = conf.get(CONF_REMOTE_ADDRESS)
    data = []
    own_at = 0
    own_reversed = False
    for word, found in _hex_words(conf[CONF_PACKET]):
        if word in ("own", "own_reversed"):
            if own_at:
                raise cv.Invalid("A packet can hold the address it is sent from once")
            own_at, own_reversed = len(data), word == "own_reversed"
            if remote is None:
                data += [0] * 6  # the firmware's to fill in
            else:
                data += remote.parts[::-1] if own_reversed else remote.parts
        elif found is None:
            raise cv.Invalid(
                f"'{word}' isn't a byte. packet: takes the bytes in hex, such as \"02 01 06\", "
                "with own where the sending address goes"
            )
        else:
            data += found
    if len(data) > WAKE_PACKET_LEN:
        raise cv.Invalid(f"A packet holds up to {WAKE_PACKET_LEN} bytes, and this one has {len(data)}")
    _advert_fields(data, "packet")
    return data, 0 if remote else own_at, own_reversed


def _wake_name(value):
    """The name `wake:<name>` uses. Same rule as an IR code's, EspidfBleKeyboard::valid_style_id."""
    value = cv.string_strict(value)
    if re.fullmatch(r"[a-z0-9_]{1,15}", value) is None:
        raise cv.Invalid(f"'{value}' cannot be a wake packet's name — use 1-15 characters of a-z, 0-9 or _")
    if value == "listen":
        raise cv.Invalid("wake:listen is the listener, so a packet needs another name")
    return value


def _wake_public(address, hint):
    """A device's own public address: the first byte of one is never odd."""
    if address.parts[0] & 1:
        raise cv.Invalid(f"{address} isn't a public Bluetooth address. {hint}")
    return address


WAKE_PACKET_SCHEMA = cv.Schema({
    cv.Required(CONF_NAME): _wake_name,
    cv.Required(CONF_PACKET): cv.string_strict,
    # Whose address it is sent from: the active host's unless a slot is named. Or
    # the TV's own remote's, for a TV that only listens to that.
    cv.Optional(CONF_SLOT): cv.int_range(min=0, max=9),
    cv.Optional(CONF_REMOTE_ADDRESS): cv.mac_address,
    cv.Optional(CONF_REMOTE_ADDRESS_TYPE): cv.one_of("public", "random", lower=True),
    cv.Optional(CONF_DURATION, default="8s"): cv.All(
        cv.positive_time_period_milliseconds,
        cv.Range(min=cv.TimePeriod(milliseconds=100), max=cv.TimePeriod(seconds=60)),
    ),
    # Bluetooth's own limits, but for the last quarter second.
    cv.Optional(CONF_INTERVAL, default="30ms"): cv.All(
        cv.positive_time_period_milliseconds,
        cv.Range(min=cv.TimePeriod(milliseconds=20), max=cv.TimePeriod(seconds=10)),
    ),
})


def _wake_packet(value):
    value = WAKE_PACKET_SCHEMA(value)
    remote = value.get(CONF_REMOTE_ADDRESS)
    if remote is None:
        if CONF_REMOTE_ADDRESS_TYPE in value:
            raise cv.Invalid(f"{CONF_REMOTE_ADDRESS_TYPE}: goes with {CONF_REMOTE_ADDRESS}:",
                             path=[CONF_REMOTE_ADDRESS_TYPE])
    elif CONF_SLOT in value:
        raise cv.Invalid(
            f"A packet is sent from a host slot's address or from {CONF_REMOTE_ADDRESS}:, not both",
            path=[CONF_SLOT],
        )
    elif value.get(CONF_REMOTE_ADDRESS_TYPE) != "random":
        _wake_public(remote, f"If the listener shows it as random, add {CONF_REMOTE_ADDRESS_TYPE}: random")
    elif remote.parts[0] >> 6 in (1, 2):
        # The stack takes the other two kinds alone.
        raise cv.Invalid(
            f"{remote} is an address its owner changes every few minutes, so nothing else can send as it",
            path=[CONF_REMOTE_ADDRESS],
        )
    _wake_bytes(value)
    return value


def _wake_listen(value):
    """true, or the address of the TV to listen as: only then does the radio pass on
    an advert meant for that TV alone."""
    if isinstance(value, str) and ":" in value:
        return _wake_public(cv.mac_address(value), f"Use {CONF_WAKE_LISTEN}: true")
    try:
        return cv.boolean(value)
    except cv.Invalid as err:
        raise cv.Invalid("Expected true, false or the TV's Bluetooth address, such as AA:BB:CC:DD:EE:FF") from err


def _remote_learn(value):
    """true, or the address of the one remote to learn, whatever it says it is."""
    if isinstance(value, str) and ":" in value:
        return cv.mac_address(value)
    try:
        return cv.boolean(value)
    except cv.Invalid as err:
        raise cv.Invalid("Expected true, false or the remote's Bluetooth address, such as AA:BB:CC:DD:EE:FF") from err


def _wake(config):
    """What the packets and the listener have to agree on between them."""
    public = {}  # address: what wants it
    names = set()
    for packet in config.get(CONF_WAKE_PACKETS, []):
        name = packet[CONF_NAME]
        if name in names:
            raise cv.Invalid(f"Two wake packets are called '{name}' — each needs its own name",
                             path=[CONF_WAKE_PACKETS])
        names.add(name)
        if packet.get(CONF_SLOT, 0) >= config[CONF_HOST_SLOTS]:
            raise cv.Invalid(
                f"Wake packet '{name}' is on slot {packet[CONF_SLOT]}, but with host_slots: "
                f"{config[CONF_HOST_SLOTS]} the slots run from 0 to {config[CONF_HOST_SLOTS] - 1}",
                path=[CONF_WAKE_PACKETS],
            )
        if CONF_REMOTE_ADDRESS in packet and packet.get(CONF_REMOTE_ADDRESS_TYPE) != "random":
            public.setdefault(str(packet[CONF_REMOTE_ADDRESS]), f"wake packet '{name}'")
    listen = config[CONF_WAKE_LISTEN]
    if isinstance(listen, MACAddress):
        public.setdefault(str(listen), f"{CONF_WAKE_LISTEN}:")
    if len(public) > 1:
        raise cv.Invalid(
            "The ESP32 has one public Bluetooth address, and it can't be "
            + " and ".join(f"{address} for {whose}" for address, whose in public.items())
            + (f". Take {CONF_WAKE_LISTEN}: out once you have the packet" if isinstance(listen, MACAddress) else ""),
            path=[CONF_WAKE_LISTEN if isinstance(listen, MACAddress) else CONF_WAKE_PACKETS],
        )
    return config


def _validate_max_key_hold(value):
    """0 disables the auto-release; anything else must be long enough to be a
    deliberate hold rather than a value that fights the press itself."""
    value = cv.positive_int(value)
    if value == 0:
        return value
    return cv.int_range(min=100, max=600000)(value)


def _api_final_validate(config):
    """api_services and ha_action both need the api component, and each leans
    on an `api:` option that recent ESPHome turns off by default
    (custom_services gates register_service() and building user_services.cpp on
    2025.11+; homeassistant_services gates device→HA action calls) —
    force-enable them so users don't have to know about it."""
    needs = {
        CONF_API_SERVICES: "custom_services",
        CONF_HA_ACTION: "homeassistant_services",
    }
    enabled = [opt for opt in needs if config.get(opt)]
    if not enabled:
        return config
    full = fv.full_config.get()
    if "api" not in full:
        raise cv.Invalid(
            f"{enabled[0]}: true requires the 'api:' component — add an 'api:' section to your config"
        )
    api_conf = full["api"]
    if isinstance(api_conf, dict):
        for opt in enabled:
            api_conf[needs[opt]] = True
    return config


def _web_final_validate(config):
    """The control page can be put behind `web_server:`'s own auth — the handler
    is registered through add_handler(), which wraps it whenever auth is set. But
    that wrapper only exists when the `web_server` component is what pulled in
    web_server_base; `captive_portal:` provides one too, and in that config the
    auth support is not compiled in at all, so the page cannot be protected by
    any means. Legal, and it works — just worth saying out loud, because the
    difference is invisible from the YAML."""
    if not config.get(CONF_WEB_CONTROL):
        return config
    full = fv.full_config.get()
    if "web_server" not in full:
        _LOGGER.warning(
            "web_control is on without a 'web_server:' section, so the control page "
            "cannot be given a username and password — anyone who can reach the device "
            "can type on the paired host. Add 'web_server:' with an 'auth:' block if the "
            "network is not one you trust."
        )
    elif isinstance(full["web_server"], dict) and "auth" not in full["web_server"]:
        _LOGGER.info(
            "web_control is on and 'web_server:' has no 'auth:' block — the control page "
            "and its endpoints are open to anything that can reach the device. Adding "
            "'auth:' to 'web_server:' puts them behind a username and password."
        )
    return config


# ESP-IDF releases that wipe a paired host's keys from memory every time it reconnects, so
# the reconnect after that is refused until the keyboard restarts (espressif/esp-idf#19286).
# bluedroid_smp_guard.cpp has the cause; these are the Bluedroid functions it wraps to stop
# that one wipe. Espressif's fix (PR #19322) is in 5.5.7 but not in 6.1.1, what ESPHome
# 2026.12 builds with: a range stays open until a release with the fix has been checked.
SMP_KEY_WIPE = (
    (cv.Version(5, 4, 5), cv.Version(5, 5, 0)),
    (cv.Version(5, 5, 6), cv.Version(5, 5, 7)),
    (cv.Version(6, 1, 1), None),
)
SMP_KEY_GUARD_WRAPS = (
    "smp_proc_pair_cmd",
    "smp_check_auth_req",
    "smp_proc_pairing_cmpl",
    "btm_sec_clear_ble_keys",
)


def _idf_version():
    """The ESP-IDF underneath the build, or None when it cannot be told (an
    Arduino build on an ESPHome without esp32.idf_version())."""
    try:
        from esphome.components.esp32 import idf_version
        return idf_version()
    except (ImportError, KeyError):
        if CORE.using_arduino:
            return None
        return CORE.data.get(KEY_CORE, {}).get(KEY_FRAMEWORK_VERSION)


def _usb_host(config):
    """The host whose usb: makes it the chip's USB port. One at most, inside
    host_slots, and a slot with no Bluetooth to set up. Only an ESP32-S3 or S31
    has the USB port, the Wi-Fi and the Bluetooth this keyboard needs together."""
    hosts = [h for h in config.get(CONF_HOSTS, []) if CONF_USB in h]
    if not hosts:
        if CONF_USB_VBUS_PIN in config:
            raise cv.Invalid(
                f"{CONF_USB_VBUS_PIN} is for the host with usb:, and no host has it",
                path=[CONF_USB_VBUS_PIN],
            )
        return config
    if len(hosts) > 1:
        raise cv.Invalid(
            "Only one host can be the USB port, and usb: is on slots "
            + " and ".join(str(h[CONF_SLOT]) for h in hosts),
            path=[CONF_HOSTS],
        )
    host = hosts[0]
    slot = host[CONF_SLOT]
    if slot >= config[CONF_HOST_SLOTS]:
        raise cv.Invalid(
            f"usb: is on slot {slot}, but with host_slots: {config[CONF_HOST_SLOTS]} "
            f"the slots run from 0 to {config[CONF_HOST_SLOTS] - 1}",
            path=[CONF_HOSTS],
        )
    for key in (CONF_PASSKEY, CONF_APPEARANCE, CONF_ADVERTISE, CONF_REMOTE_CODES, CONF_REMOTE_IDENTITY):
        if key in host:
            raise cv.Invalid(
                f"Host slot {slot} is the USB port, which has no Bluetooth, so {key}: "
                "doesn't apply to it",
                path=[CONF_HOSTS],
            )
    from esphome.components.esp32 import get_esp32_variant
    from esphome.components.esp32 import const as esp32_const

    variant = get_esp32_variant()
    if variant not in (esp32_const.VARIANT_ESP32S3, esp32_const.VARIANT_ESP32S31):
        why = {
            esp32_const.VARIANT_ESP32S2: "has no Bluetooth",
            esp32_const.VARIANT_ESP32P4: "has no Wi-Fi or Bluetooth of its own",
            esp32_const.VARIANT_ESP32H4: "has no Wi-Fi",
        }.get(variant, "has no USB port of its own")
        name = esp32_const.VARIANT_FRIENDLY.get(variant, variant)
        raise cv.Invalid(
            f"usb: needs an ESP32-S3 or S31, the chips with a USB port, Wi-Fi and "
            f"Bluetooth together. The {name} {why}",
            path=[CONF_HOSTS],
        )
    if CONF_USB_VBUS_PIN in config and variant == esp32_const.VARIANT_ESP32S31:
        raise cv.Invalid(
            f"{CONF_USB_VBUS_PIN} isn't available on the ESP32-S31",
            path=[CONF_USB_VBUS_PIN],
        )
    return config


def _usb_final_validate(config):
    """The USB port is this component's alone, and the logger must not write to it."""
    if not any(CONF_USB in h for h in config.get(CONF_HOSTS, [])):
        return config
    full = fv.full_config.get()
    clash = [name for name in USB_PORT_COMPONENTS if name in full]
    if clash:
        raise cv.Invalid(
            "usb: drives the USB port itself, so it can't share the port with "
            f"{', '.join(clash)}: remove {'it' if len(clash) == 1 else 'them'}"
        )
    try:
        from esphome.components import logger

        uart = logger.configured_hardware_uart()
    except (ImportError, AttributeError):
        return config
    if uart == "USB_CDC":
        raise cv.Invalid(
            "usb: and logger's hardware_uart: USB_CDC both want the USB port. Set "
            "hardware_uart: UART0 to log on the board's UART port"
        )
    if uart == "USB_SERIAL_JTAG":
        _LOGGER.warning(
            "The USB port becomes the keyboard at start-up, so the logger's USB_SERIAL_JTAG "
            "goes quiet there. For serial logs set hardware_uart: UART0 and use the "
            "board's UART port; wireless logs are unaffected."
        )
    return config


def _final_validate(config):
    config = _api_final_validate(config)
    config = _usb_final_validate(config)
    return _web_final_validate(config)


FINAL_VALIDATE_SCHEMA = _final_validate

CONFIG_SCHEMA = cv.All(
    cv.Schema({
        cv.GenerateID(): cv.declare_id(EspidfBleKeyboard),
        cv.Optional(CONF_DEVICE_NAME, default="ESP32 BLE KB"): cv.All(cv.string, cv.Length(max=29)),
        cv.Optional(CONF_KEY_DELAY_MS, default=80): cv.int_range(min=2, max=10000),
        # Safety net for a hold whose release never arrives. 0 (the default)
        # means a held key stays down until something releases it — a
        # push-to-talk key has no natural maximum, so nothing is imposed.
        cv.Optional(CONF_MAX_KEY_HOLD_MS, default=0): _validate_max_key_hold,
        cv.Optional(CONF_PASSKEY): cv.int_range(min=0, max=999999),
        cv.Optional(CONF_PASSKEY_MODE, default=PASSKEY_MODE_LEGACY): cv.one_of(
            PASSKEY_MODE_LEGACY,
            PASSKEY_MODE_SECURE_CONNECTIONS,
            lower=True,
        ),
        cv.Optional(CONF_WEB_CONTROL, default=False): cv.boolean,
        # Refuse requests addressed to a host name this device does not answer
        # to. A page on another site can re-point its own domain at this device
        # and the browser will then call its requests same-origin, which is the
        # one way round the cross-site check; the name it was addressed by is
        # what gives it away. An address or a .local name always passes.
        cv.Optional(CONF_WEB_HOST_CHECK, default=True): cv.boolean,
        # Extra names that count as this device — a reverse proxy's domain, a
        # DNS entry, whatever the setup uses. Anything here is trusted as fully
        # as the device's own address, so list only names you control.
        cv.Optional(CONF_WEB_ALLOWED_HOSTS, default=[]): cv.ensure_list(cv.string_strict),
        # Let the page be shown inside a frame on another site. Off by default: a
        # framed page is still on its own origin, so every same-origin check here
        # is satisfied while the click that triggered it belongs to whoever built
        # the frame. Only the page's own origin may frame it — which includes Home
        # Assistant serving it through its own proxy. Turn it on only to embed the
        # device's address in a dashboard you run yourself.
        cv.Optional(CONF_WEB_ALLOW_FRAMING, default=False): cv.boolean,
        # Other keyboards this one's page can drive, over Wi-Fi. Anyone who can
        # use this page can drive them too: their logins are stored here.
        cv.Optional(CONF_PEERS): cv.All(
            cv.ensure_list(PEER_SCHEMA),
            cv.Length(min=1, max=MAX_PEERS, msg=f"Between 1 and {MAX_PEERS} peers"),
            _unique_peer_names,
        ),
        # Names the progmem array that carries the gzipped control page. Only
        # emitted when web_control is on; harmless when it isn't.
        cv.GenerateID(CONF_WEB_PAGE_DATA_ID): cv.declare_id(cg.uint8),
        # Auto-register the documented HA services (run_action, mouse_move, ...)
        # from C++ — requires the `api:` component. Off by default: configs that
        # pasted the manual `api: services:` snippets would get duplicate names.
        cv.Optional(CONF_API_SERVICES, default=False): cv.boolean,
        # Let `ha_action:` strings fire Home Assistant actions from the device
        # (IR blasters, scripts, scenes) — requires the `api:` component. Off by
        # default: the web page is unauthenticated, so LAN-reachable HA calls
        # must be a deliberate choice, doubly gated by HA's own per-device
        # "allow the device to perform actions" toggle.
        cv.Optional(CONF_HA_ACTION, default=False): cv.boolean,
        cv.Optional(CONF_MOUSE_SENSITIVITY, default=1.0): cv.float_range(min=0.1, max=10.0),
        cv.Optional(CONF_MOUSE_ACCEL, default=0.15): cv.float_range(min=0.0, max=2.0),
        cv.Optional(CONF_MOUSE_MAX_SPEED, default=4.0): cv.float_range(min=0.5, max=20.0),
        cv.Optional(CONF_SCROLL_SENSITIVITY, default=2.0): cv.float_range(min=0.1, max=10.0),
        cv.Optional(CONF_SCREEN_WIDTH, default=1920): cv.int_range(min=1, max=32767),
        cv.Optional(CONF_SCREEN_HEIGHT, default=1080): cv.int_range(min=1, max=32767),
        cv.Optional(CONF_MOUSE_GOTO_SCALE, default=1.0): cv.float_range(min=0.05, max=20.0),
        cv.Optional(CONF_MOUSE_GOTO_SCALE_X): cv.float_range(min=0.05, max=20.0),
        cv.Optional(CONF_MOUSE_GOTO_SCALE_Y): cv.float_range(min=0.05, max=20.0),
        cv.Optional(CONF_MONITORS): cv.ensure_list(MONITOR_SCHEMA),
        cv.Optional(CONF_KEYBOARD_LAYOUT, default="us"): cv.one_of(*SUPPORTED_LAYOUTS, lower=True),
        cv.Optional(CONF_UNICODE_INPUT, default="fold"): cv.one_of(*UNICODE_INPUTS, lower=True),
        # Feed the BLE Battery Service, which hosts show in their Bluetooth
        # settings. Any sensor reading 0-100 will do; without this the service
        # is still advertised and reports a fixed 100%.
        cv.Optional(CONF_BATTERY_LEVEL): cv.use_id(sensor.Sensor),
        # Listen between keystrokes for the paired hosts' own advertising, which
        # the bond's identity key (IRK) lets the stack recognise through a phone's
        # rotating address — for the presence sensors, and for the page, which can
        # mark a host it heard. Off by default: the radio then spends about a
        # tenth of its time listening.
        cv.Optional(CONF_PRESENCE_SCAN, default=False): cv.boolean,
        # How much the Bluetooth stack says for itself. Its warnings and errors
        # are the only account of what went wrong inside it — a pairing it
        # threw away, a send it could not allocate — so they stay unless a
        # board short of flash gives them up.
        cv.Optional(CONF_BLUETOOTH_LOGS, default="warnings"): cv.one_of(
            *BLUETOOTH_LOGS, lower=True
        ),
        # The original ESP32's Bluetooth controller keeps 15 KB of internal memory
        # for Classic Bluetooth, which this keyboard never uses. Handed back to the
        # heap at start-up, where the keyboard has least to spare. false keeps it
        # reserved. No effect on the other chips, which have no Classic Bluetooth.
        cv.Optional(CONF_RELEASE_CLASSIC_BT_MEMORY, default=True): cv.boolean,
        # IR codes (ir_codes.cpp): learned from a remote through the receiver,
        # sent with the ir:<name> action through the transmitter. Either alone is
        # allowed: a receiver only learns, a transmitter only sends pasted codes.
        # The carrier is what a learned code is sent at — a receiver hears the
        # code with its carrier already taken off.
        cv.Optional(CONF_IR_TRANSMITTER): cv.use_id(remote_base.RemoteTransmitterBase),
        cv.Optional(CONF_IR_RECEIVER): cv.use_id(remote_base.RemoteReceiverBase),
        cv.Optional(CONF_IR_CARRIER_FREQUENCY, default="38kHz"): cv.All(
            cv.frequency, cv.Range(min=1000, max=500000)
        ),
        # The PC Helper: the real cursor, monitor layout, volume and app in
        # front, from docs/pc_helper.bat on the PC that is the active host.
        cv.Optional(CONF_PC_HELPER): PC_HELPER_SCHEMA,
        # Turn a TV on over Bluetooth with wake:<name>, and listen for the packet its
        # own remote sends with wake:listen (wake_packets.cpp).
        cv.Optional(CONF_WAKE_PACKETS): cv.All(
            cv.ensure_list(_wake_packet),
            cv.Length(max=MAX_WAKE_PACKETS, msg=f"At most {MAX_WAKE_PACKETS} wake packets"),
        ),
        cv.Optional(CONF_WAKE_LISTEN, default=False): _wake_listen,
        # Log what a TV remote's buttons send with remote:learn (remote_learn.cpp).
        cv.Optional(CONF_REMOTE_LEARN, default=False): _remote_learn,
        cv.Optional(CONF_CUSTOM_TEXT_ID): cv.ensure_list(cv.use_id(cg.EntityBase)),
        cv.Optional(CONF_SOURCES): cv.All(
            cv.ensure_list(_validate_source),
            cv.Length(
                max=MAX_SOURCES,
                msg=f"At most {MAX_SOURCES} sources — "
                    "they all travel in one 255-character Home Assistant state",
            ),
        ),
        # Every non-internal ESPHome button in the config is listed on the web
        # control page. use_id (not a name string) so a typo fails the build.
        cv.Optional(CONF_EXPOSE_BUTTONS, default=True): cv.boolean,
        cv.Optional(CONF_HIDE_BUTTONS): cv.ensure_list(cv.use_id(button.Button)),
        cv.Optional(CONF_HOST_SLOTS, default=4): cv.int_range(min=1, max=10),
        cv.Optional(CONF_HOSTS): cv.All(cv.ensure_list(cv.All(HOST_SCHEMA, _host_identity, _host_screen))),
        # A board on its own power: VBUS from the USB cable, through a divider
        # to 3.3 V, so pulling the cable out reads as unplugged rather than as
        # the PC asleep.
        cv.Optional(CONF_USB_VBUS_PIN): pins.internal_gpio_input_pin_number,
        # The Home Assistant cards take host_names, and it gets copied here; say
        # where names go rather than leave ESPHome's bare "invalid option".
        cv.Optional("host_names"): cv.invalid(
            "host_names is an option of the Home Assistant cards. Here, name a host "
            "with name: in its hosts: entry"
        ),
        cv.Optional(CONF_ON_RSSI_ABOVE): automation.validate_automation({
            cv.GenerateID(automation.CONF_TRIGGER_ID): cv.declare_id(RssiAboveTrigger),
            cv.Required(CONF_THRESHOLD): cv.int_range(min=-127, max=0),
        }),
        cv.Optional(CONF_ON_RSSI_BELOW): automation.validate_automation({
            cv.GenerateID(automation.CONF_TRIGGER_ID): cv.declare_id(RssiBelowTrigger),
            cv.Required(CONF_THRESHOLD): cv.int_range(min=-127, max=0),
        }),
        cv.Optional(CONF_ON_CONNECT): automation.validate_automation({
            cv.GenerateID(automation.CONF_TRIGGER_ID): cv.declare_id(ConnectTrigger),
        }),
        cv.Optional(CONF_ON_DISCONNECT): automation.validate_automation({
            cv.GenerateID(automation.CONF_TRIGGER_ID): cv.declare_id(DisconnectTrigger),
        }),
        cv.Optional(CONF_ON_HOST_SWITCH): automation.validate_automation({
            cv.GenerateID(automation.CONF_TRIGGER_ID): cv.declare_id(HostSwitchTrigger),
        }),
        cv.Optional(CONF_ON_PAIR_REFUSED): automation.validate_automation({
            cv.GenerateID(automation.CONF_TRIGGER_ID): cv.declare_id(PairRefusedTrigger),
        }),
    }).extend(cv.COMPONENT_SCHEMA),
    _web_control_schema,
    _pc_helper_key_chars,
    _wake,
    _usb_host,
)


# The device's budget for a request line plus every request header, in bytes.
# ESPHome's web_server sets it to 1024, and a browser alone spends ~800 of that.
# Through Home Assistant's proxy (hass_ingress, which passes the browser's
# headers on and adds five of its own) a request came to about 1000 bytes in a
# local stand-in for it with a Nabu Casa-length host name, so a longer user
# agent or language list goes over — and the device answers 431 before any
# handler runs. The buffer is heap, grown only as far as a request needs and
# freed when it ends, and the server parses one request at a time, so a larger
# limit costs nothing until a request is that big. ESPHome caps a form POST's
# body with the same setting, and that is why it is 4096 rather than 2048: a
# macro of 1000 characters (MAX_MACRO_LEN) is up to 3 KB once form-encoded, and
# is saved, copied to a linked keyboard and restored in one request. ESP-IDF 6.1
# still grows the buffer per request, and ESPHome reads a body at its own size.
HTTPD_MAX_REQ_HDR_LEN = 4096


# Priority -1000 is ESPHome's FINAL: after every component's to_code, including
# web_server_idf's, which is where the 1024 is set — and the last one to set it
# wins. A value the user put in sdkconfig_options wins over ours, and is set
# again here for that reason: web_server_idf's 1024 lands after the user's
# options are applied, so without this their value was silently replaced
# (measured: "3000" in sdkconfig_options came out as 1024).
@coroutine_with_priority(-1000.0)
async def _raise_httpd_header_limit():
    framework = CORE.config.get("esp32", {}).get("framework", {})
    user = framework.get("sdkconfig_options", {}).get("CONFIG_HTTPD_MAX_REQ_HDR_LEN")
    try:
        value = HTTPD_MAX_REQ_HDR_LEN if user is None else int(str(user), 0)
    except ValueError:
        return  # not a number; leave it to ESPHome to report
    from esphome.components.esp32 import add_idf_sdkconfig_option
    add_idf_sdkconfig_option("CONFIG_HTTPD_MAX_REQ_HDR_LEN", value)


def _user_sdkconfig():
    """What the user's own sdkconfig_options sets."""
    return CORE.config.get("esp32", {}).get("framework", {}).get("sdkconfig_options", {})


def _sdkconfig_default(name, value):
    """Set an sdkconfig option unless something has set it already. A value in
    the user's sdkconfig_options wins, whichever order the generators run in."""
    try:
        from esphome.components.esp32 import set_idf_sdkconfig_default
    except ImportError:
        # ESPHome from before that helper: the user's options are all there is
        # to defer to.
        if name in _user_sdkconfig():
            return
        try:
            from esphome.components.esp32 import add_idf_sdkconfig_option
        except ImportError:
            return
        add_idf_sdkconfig_option(name, value)
        return
    set_idf_sdkconfig_default(name, value)


def _bluetooth_logs(config):
    """Build in as much of Bluedroid's own logging as bluetooth_logs asks for."""
    # The GATT client (CONFIG_BT_GATTC_ENABLE) stays in the build, though only
    # remote_learn: calls it and it is 41 KB: it is what answers an indication a host
    # sends the keyboard. Android sends its Service Changed indication to every
    # bonded device, subscribed or not, and waits 30 seconds for the answer; a
    # keyboard built without the client never gives one. Leaving it out was
    # tried on 2026-11-16 and taken back the next day: a phone needed pairing
    # again within the hour, which nothing in the source had predicted.
    logs = config[CONF_BLUETOOTH_LOGS]
    if logs == "none":
        _sdkconfig_default("CONFIG_BT_STACK_NO_LOG", True)
    elif logs == "errors":
        user = _user_sdkconfig()
        for layer in BT_LOG_LAYERS:
            stem = f"CONFIG_BT_LOG_{layer}_TRACE_LEVEL"
            # Each level is one choice of several; a layer the user has set by
            # hand is left with theirs rather than given two.
            if not any(str(key).startswith(stem) for key in user):
                _sdkconfig_default(f"{stem}_ERROR", True)


def _goto_needs_a_way(desk):
    """Whether mouse_goto has to look for its way over a desktop (goto_route.h). It goes
    down half the desktop's height from the primary's top, across, then up or down, and on
    monitors side by side that all have that row, those runs never leave them."""
    monitors = desk.get(CONF_MONITORS, [])
    primary = next((mon for mon in monitors if mon[CONF_PRIMARY]), None)
    if primary is None:
        return False
    row = primary[CONF_Y] + desk[CONF_SCREEN_HEIGHT] // 2
    return any(not mon[CONF_Y] + 16 <= row < mon[CONF_Y] + mon[CONF_HEIGHT] - 16 for mon in monitors)


def _usb_to_code(var, host, config):
    """The USB port (usb_hid.cpp): Espressif's esp_tinyusb and the HID
    interfaces usb: asks for. Nothing of it is built for a config without usb:."""
    from esphome.components.esp32 import add_idf_component, add_idf_sdkconfig_option

    mode = host[CONF_USB]
    cg.add_define("USE_BLE_KB_USB")
    if mode in ("keyboard", "all"):
        cg.add_define("BLE_KB_USB_KEYBOARD")
    if mode in ("mouse", "all"):
        cg.add_define("BLE_KB_USB_MOUSE")
    cg.add(var.set_usb_slot(host[CONF_SLOT]))
    if CONF_USB_VBUS_PIN in config:
        cg.add(var.set_usb_vbus_pin(config[CONF_USB_VBUS_PIN]))
    add_idf_component(name="espressif/esp_tinyusb", ref=ESP_TINYUSB_REF)
    # A keyboard, a mouse and one more for media keys, power and the absolute
    # pointer: three interfaces for all, two for either alone.
    add_idf_sdkconfig_option("CONFIG_TINYUSB_HID_COUNT", 3 if mode == "all" else 2)
    # The descriptors come from usb_hid.cpp, not esp_tinyusb's Kconfig defaults.
    add_idf_sdkconfig_option("CONFIG_TINYUSB_DESC_USE_ESPRESSIF_VID", False)
    add_idf_sdkconfig_option("CONFIG_TINYUSB_DESC_USE_DEFAULT_PID", False)


def _wake_to_code(var, config):
    """The wake packets and the listener (wake_packets.cpp), and learning a remote's
    buttons (remote_learn.cpp). Nothing of any is built for a config with none."""
    packets = config.get(CONF_WAKE_PACKETS, [])
    listen = config[CONF_WAKE_LISTEN]
    learn = config[CONF_REMOTE_LEARN]
    if not packets and not listen and not learn:
        return
    from esphome.components.esp32 import add_idf_sdkconfig_option, get_esp32_variant

    cg.add_define("USE_BLE_KB_WAKE")
    # On by default; the scan parameters also put the stack's own address back.
    add_idf_sdkconfig_option("CONFIG_BT_BLE_42_SCAN_EN", True)
    public = listen if isinstance(listen, MACAddress) else None
    for packet in packets:
        data, own_at, own_reversed = _wake_bytes(packet)
        remote = packet.get(CONF_REMOTE_ADDRESS)
        source = "WAKE_FROM_SLOT"
        if remote is not None:
            source = "WAKE_FROM_RANDOM" if packet.get(CONF_REMOTE_ADDRESS_TYPE) == "random" else "WAKE_FROM_PUBLIC"
            if source == "WAKE_FROM_PUBLIC":
                public = remote
        cg.add(var.add_wake_packet(cg.StructInitializer(
            espidf_ble_keyboard_ns.struct("WakePacket"),
            ("name", packet[CONF_NAME]),
            ("data", cg.ArrayInitializer(*(HexInt(byte) for byte in data))),
            ("len", len(data)),
            ("own_at", own_at),
            ("own_reversed", own_reversed),
            ("slot", packet.get(CONF_SLOT, -1)),
            ("source", getattr(espidf_ble_keyboard_ns, source)),
            ("remote", cg.ArrayInitializer(*(HexInt(part) for part in (remote.parts if remote else [0] * 6)))),
            # Bluetooth counts it in 0.625 ms
            ("interval", int(packet[CONF_INTERVAL].total_milliseconds * 1.6)),
            ("duration_ms", int(packet[CONF_DURATION].total_milliseconds)),
        )))
    if public is not None:
        cg.add(var.set_wake_public_address(cg.ArrayInitializer(*(HexInt(part) for part in public.parts))))
    if listen:
        cg.add_define("USE_BLE_KB_WAKE_LISTEN")
        cg.add(var.set_wake_listen_as_tv(isinstance(listen, MACAddress)))
        # Report each different packet of a device once, not each device once: a
        # remote can send more than one kind. The ESP32-C2 has no such choice.
        variant = get_esp32_variant()
        if variant != "ESP32C2":
            chip = {"ESP32": "BTDM", "ESP32C3": "BT_CTRL", "ESP32S3": "BT_CTRL"}.get(variant, "BT_LE")
            _sdkconfig_default(f"CONFIG_{chip}_SCAN_DUPL_TYPE_DATA_DEVICE", True)
    if learn:
        # It keeps the radio quiet the way the listener does, so USE_BLE_KB_WAKE too.
        cg.add_define("USE_BLE_KB_REMOTE_LEARN")
        # The reports of one remote that can be listened to at once: 5 without this.
        _sdkconfig_default("CONFIG_BT_GATTC_NOTIF_REG_MAX", 16)
        if isinstance(learn, MACAddress):
            cg.add(var.set_learn_only(cg.ArrayInitializer(*(HexInt(part) for part in learn.parts))))


def _remote_codes_to_code(var, host):
    """A host's remote_codes: (remote_codes.cpp). Not built for a config with none."""
    description, number, size, release = _remote_codes_parts(host[CONF_REMOTE_CODES])
    cg.add_define("USE_BLE_KB_REMOTE_CODES")
    cg.add(var.add_remote_codes(cg.StructInitializer(
        espidf_ble_keyboard_ns.struct("RemoteCodes"),
        ("slot", host[CONF_SLOT]),
        ("id", number),
        ("size", size),
        ("len", len(description)),
        ("description", cg.ArrayInitializer(*(HexInt(byte) for byte in description))),
        ("release", cg.ArrayInitializer(*(HexInt(byte) for byte in release or [0]))),
    )))


def _remote_identity_to_code(var, host):
    """A host's remote_identity: (RemoteIdentity). Not built for a config with none."""
    name, ids, advert = _remote_identity_parts(host[CONF_REMOTE_IDENTITY])
    # One host told something else than the others is what remote_codes: has the code for.
    cg.add_define("USE_BLE_KB_REMOTE_CODES")
    cg.add_define("USE_BLE_KB_REMOTE_IDENTITY")
    # The kind of device it is stands in the advert, and a host can ask for it once more when
    # it has connected. appearance: on the same host goes before the remote's.
    for kind, at, size in _advert_fields(advert, "advert") if advert else ():
        if kind != 0x19 or size < 2:
            continue
        if CONF_APPEARANCE in host:
            advert[at : at + 2] = int(host[CONF_APPEARANCE]).to_bytes(2, "little")
        else:
            cg.add(var.set_host_slot_appearance(host[CONF_SLOT], HexInt(int.from_bytes(advert[at : at + 2], "little"))))
        break
    cg.add(var.add_remote_identity(cg.StructInitializer(
        espidf_ble_keyboard_ns.struct("RemoteIdentity"),
        ("slot", host[CONF_SLOT]),
        ("name", name),
        ("ids", cg.ArrayInitializer(*(HexInt(byte) for byte in ids or [0]))),
        ("len", len(advert)),
        ("advert", cg.ArrayInitializer(*(HexInt(byte) for byte in advert or [0]))),
    )))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    cg.add(var.set_device_name(config[CONF_DEVICE_NAME]))
    cg.add(var.set_key_delay_ms(config[CONF_KEY_DELAY_MS]))
    cg.add(var.set_max_key_hold_ms(config[CONF_MAX_KEY_HOLD_MS]))

    if CONF_PASSKEY in config:
        cg.add(var.set_passkey(config[CONF_PASSKEY]))

    cg.add(var.set_passkey_secure_connections(
        config[CONF_PASSKEY_MODE] == PASSKEY_MODE_SECURE_CONNECTIONS
    ))

    cg.add(var.set_host_slots(config[CONF_HOST_SLOTS]))
    cg.add(var.set_mouse_sensitivity(config[CONF_MOUSE_SENSITIVITY]))
    cg.add(var.set_mouse_accel(config[CONF_MOUSE_ACCEL]))
    cg.add(var.set_mouse_max_speed(config[CONF_MOUSE_MAX_SPEED]))
    cg.add(var.set_scroll_sensitivity(config[CONF_SCROLL_SENSITIVITY]))
    cg.add(var.set_screen_size(config[CONF_SCREEN_WIDTH], config[CONF_SCREEN_HEIGHT]))
    cg.add(var.set_mouse_goto_scale(config[CONF_MOUSE_GOTO_SCALE]))
    if CONF_MOUSE_GOTO_SCALE_X in config:
        cg.add(var.set_mouse_goto_scale_x(config[CONF_MOUSE_GOTO_SCALE_X]))
    if CONF_MOUSE_GOTO_SCALE_Y in config:
        cg.add(var.set_mouse_goto_scale_y(config[CONF_MOUSE_GOTO_SCALE_Y]))
    for mon in config.get(CONF_MONITORS, []):
        cg.add(var.add_monitor(mon[CONF_X], mon[CONF_Y], mon[CONF_WIDTH], mon[CONF_HEIGHT], mon[CONF_PRIMARY]))
    if any(_goto_needs_a_way(desk) for desk in (config, *config.get(CONF_HOSTS, []))):
        cg.add_define("USE_BLE_KB_GOTO_ROUTE")
    cg.add(var.set_keyboard_layout(config[CONF_KEYBOARD_LAYOUT]))
    cg.add(var.set_unicode_input(UNICODE_INPUTS[config[CONF_UNICODE_INPUT]]))

    if CONF_BATTERY_LEVEL in config:
        battery = await cg.get_variable(config[CONF_BATTERY_LEVEL])
        cg.add(var.set_battery_sensor(battery))

    if CONF_IR_TRANSMITTER in config or CONF_IR_RECEIVER in config:
        cg.add_define("USE_BLE_KB_IR")
        cg.add(var.set_ir_carrier(int(config[CONF_IR_CARRIER_FREQUENCY])))
        if CONF_IR_TRANSMITTER in config:
            cg.add(var.set_ir_transmitter(await cg.get_variable(config[CONF_IR_TRANSMITTER])))
        if CONF_IR_RECEIVER in config:
            receiver = await cg.get_variable(config[CONF_IR_RECEIVER])
            cg.add(var.set_ir_receiver(receiver))
            # From ESPHome 2026.11 a receiver's listener slots are counted at
            # codegen; before that, registering was a plain call.
            if hasattr(remote_base, "add_listener"):
                remote_base.add_listener(receiver, var.get_ir_listener())
            else:
                cg.add(receiver.register_listener(var.get_ir_listener()))

    if CONF_PC_HELPER in config:
        cg.add_define("USE_BLE_KB_PC_HELPER")
        helper = config[CONF_PC_HELPER]
        cg.add(var.set_pc_helper(helper[CONF_KEY], helper[CONF_PORT]))

    if config[CONF_RELEASE_CLASSIC_BT_MEMORY]:
        cg.add_define("USE_BLE_KB_RELEASE_CLASSIC_BT")

    if config[CONF_PRESENCE_SCAN]:
        cg.add_define("USE_BLE_KB_PRESENCE")
        # On by default wherever the 4.2 advertising this component needs is,
        # but a config that turned it off would fail to link the scan calls.
        try:
            from esphome.components.esp32 import add_idf_sdkconfig_option
            add_idf_sdkconfig_option("CONFIG_BT_BLE_42_SCAN_EN", True)
        except ImportError:
            pass

    _wake_to_code(var, config)

    if CONF_HOSTS in config:
        for host in config[CONF_HOSTS]:
            if CONF_NAME in host:
                cg.add(var.set_host_slot_name(host[CONF_SLOT], host[CONF_NAME]))
            if CONF_PASSKEY in host:
                sc = host[CONF_PASSKEY_MODE] == PASSKEY_MODE_SECURE_CONNECTIONS
                cg.add(var.set_host_slot_passkey(host[CONF_SLOT], host[CONF_PASSKEY], sc))
            if CONF_LAYOUT in host:
                cg.add(var.set_host_slot_layout(host[CONF_SLOT], host[CONF_LAYOUT]))
            if CONF_APPEARANCE in host:
                cg.add(var.set_host_slot_appearance(host[CONF_SLOT], host[CONF_APPEARANCE]))
            if CONF_ADVERTISE in host:
                cg.add(var.set_host_slot_advertise(host[CONF_SLOT], host[CONF_ADVERTISE]))
            if CONF_REMOTE_CODES in host:
                _remote_codes_to_code(var, host)
            if CONF_REMOTE_IDENTITY in host:
                _remote_identity_to_code(var, host)
            # _host_screen gives both sizes to every host with a desktop of its own.
            if CONF_SCREEN_WIDTH in host:
                cg.add_define("USE_BLE_KB_HOST_MONITORS")
                cg.add(var.set_host_slot_screen(
                    host[CONF_SLOT], host[CONF_SCREEN_WIDTH], host[CONF_SCREEN_HEIGHT]))
                for mon in host.get(CONF_MONITORS, []):
                    cg.add(var.add_host_slot_monitor(
                        host[CONF_SLOT], mon[CONF_X], mon[CONF_Y], mon[CONF_WIDTH], mon[CONF_HEIGHT],
                        mon[CONF_PRIMARY]))
            if CONF_KEY_DELAY_MS in host or CONF_UNICODE_INPUT in host:
                method = host.get(CONF_UNICODE_INPUT)
                cg.add(var.set_host_slot_typing(
                    host[CONF_SLOT], host.get(CONF_KEY_DELAY_MS, 0),
                    0xFF if method is None else UNICODE_INPUTS[method]))
            for name, act in host.get(CONF_ACTIONS, {}).items():
                cg.add(var.set_host_slot_override(host[CONF_SLOT], name, act))
            if CONF_USB in host:
                _usb_to_code(var, host, config)

    if CONF_CUSTOM_TEXT_ID in config:
        cg.add_define("USE_TEXT")
        for i, text_id in enumerate(config[CONF_CUSTOM_TEXT_ID]):
            text_entity = await cg.get_variable(text_id)
            cg.add(var.add_custom_text(text_entity))
            cg.add(var.register_button(f"Send {text_id.id}", f"send_custom_text:{i}"))

    for src in config.get(CONF_SOURCES, []):
        key = src[CONF_KEY]
        if CONF_SRC_SENSOR in src:
            ent = await cg.get_variable(src[CONF_SRC_SENSOR])
            cg.add(var.add_source_sensor(key, ent, src.get(CONF_UNIT, ""),
                                      src.get(CONF_DECIMALS, -1)))
        elif CONF_SRC_TEXT_SENSOR in src:
            ent = await cg.get_variable(src[CONF_SRC_TEXT_SENSOR])
            cg.add(var.add_source_text_sensor(key, ent))
        elif CONF_SRC_BINARY_SENSOR in src:
            ent = await cg.get_variable(src[CONF_SRC_BINARY_SENSOR])
            cg.add(var.add_source_binary_sensor(key, ent))
        else:
            # Same define custom_text_id sets, and for the same reason: the
            # text/text.h include and everything touching it is behind it.
            cg.add_define("USE_TEXT")
            ent = await cg.get_variable(src[CONF_SRC_TEXT])
            cg.add(var.add_source_text(key, ent))

    cg.add(var.set_expose_buttons(config[CONF_EXPOSE_BUTTONS]))
    for btn_id in config.get(CONF_HIDE_BUTTONS, []):
        cg.add(var.add_hidden_button(await cg.get_variable(btn_id)))

    if config[CONF_API_SERVICES]:
        cg.add(var.set_api_services(True))

    if config[CONF_HA_ACTION]:
        cg.add(var.set_ha_action(True))

    if config[CONF_WEB_CONTROL]:
        cg.add_define("USE_BLE_KEYBOARD_WEB_CONTROL")
        cg.add(var.set_web_control(True))
        from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID
        base = await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID])
        cg.add(var.set_web_server_base(base))

        cg.add(var.set_web_host_check(config[CONF_WEB_HOST_CHECK]))
        cg.add(var.set_web_allow_framing(config[CONF_WEB_ALLOW_FRAMING]))
        CORE.add_job(_raise_httpd_header_limit)  # see HTTPD_MAX_REQ_HDR_LEN

        # Lowercased here rather than on the device: host names are
        # case-insensitive, and doing it at codegen keeps the comparison in the
        # request path a plain string equality.
        for allowed in config[CONF_WEB_ALLOWED_HOSTS]:
            cg.add(var.add_web_allowed_host(allowed.lower()))

        if config.get(CONF_PEERS):
            cg.add_define("USE_BLE_KB_PEERS")
            for peer in config[CONF_PEERS]:
                cg.add(var.add_peer(peer[CONF_NAME], peer[CONF_URL],
                                    peer[CONF_USERNAME], peer[CONF_PASSWORD]))

        # Compress the control page into the firmware. Stored raw it was 243 KB
        # of flash — the single largest thing in the image, 15% of it — and the
        # device also had to push all 243 KB down a TCP connection on every page
        # load. Gzipped it is under a third of that, and the handler serves the
        # bytes straight from flash with Content-Encoding: gzip, which is how
        # ESPHome's own web UI serves its index too.
        #
        # This is deliberately a codegen step rather than a checked-in blob: the
        # page changes often, and a generated file committed beside it would
        # drift the first time someone edited one without the other. It cannot be
        # written into the build tree either — writer.copy_src_tree() deletes any
        # source file there that a component doesn't declare.
        page = Path(__file__).parent / "web_page.html"
        if not page.is_file():
            raise EsphomeError(
                f"web_control needs the control page at {page}, but it is not there. "
                "If this component came from a git source, the checkout is incomplete."
            )
        # Normalised to LF so a Windows checkout with core.autocrlf serves the
        # same bytes as a Linux one, and mtime=0 so the same page always gzips to
        # the same array — otherwise every build would look changed.
        html = page.read_bytes().replace(b"\r\n", b"\n")
        # Parts of the page only some builds use, such as the IR codes' list and
        # Learn, are left out of the rest. A page whose markers don't pair up is
        # stored whole instead: those parts then only report a missing endpoint.
        try:
            from .page_minify import strip_page_features

            features = set()
            if CONF_IR_TRANSMITTER in config or CONF_IR_RECEIVER in config:
                features.add("ir")
            if CONF_PC_HELPER in config:
                features.add("pc_helper")
            if any(CONF_USB in h for h in config.get(CONF_HOSTS, [])):
                features.add("usb")
            html = strip_page_features(html.decode("utf-8"), features).encode("utf-8")
        except Exception as err:  # noqa: BLE001
            _LOGGER.warning("The control page's optional parts could not be left out (%s).", err)
        # Comments and indentation out before gzip — about half the page, and
        # ~60 KB of flash. See page_minify.py for what is and isn't touched. It
        # never fails a build: anything it can't account for ships the page as
        # written.
        try:
            from .page_minify import minify_page

            html = minify_page(html.decode("utf-8")).encode("utf-8")
        except Exception as err:  # noqa: BLE001 — any failure means "don't minify"
            _LOGGER.warning(
                "The control page could not be minified (%s); it is stored as written, "
                "which costs about 60 KB more flash.", err
            )
        gz = gzip.compress(html, 9, mtime=0)
        arr = cg.progmem_array(
            config[CONF_WEB_PAGE_DATA_ID], [HexInt(b) for b in gz]
        )
        cg.add(var.set_web_page(arr, len(gz)))

    # set_setup_priority() removed in ESPHome 2026.x
    # Priority is now set via get_setup_priority() override in the C++ header

    for conf in config.get(CONF_ON_RSSI_ABOVE, []):
        trigger = cg.new_Pvariable(conf[automation.CONF_TRIGGER_ID], var, conf[CONF_THRESHOLD])
        await automation.build_automation(trigger, [(cg.int_, "rssi")], conf)

    for conf in config.get(CONF_ON_RSSI_BELOW, []):
        trigger = cg.new_Pvariable(conf[automation.CONF_TRIGGER_ID], var, conf[CONF_THRESHOLD])
        await automation.build_automation(trigger, [(cg.int_, "rssi")], conf)

    # The host events are built only for a config that uses one (the select
    # platform turns them on too), so a config without them compiles as before.
    host_events = (
        (CONF_ON_CONNECT, [(cg.int_, "slot"), (cg.std_string, "mac")]),
        (CONF_ON_DISCONNECT, [(cg.int_, "slot")]),
        (CONF_ON_HOST_SWITCH, [(cg.int_, "from"), (cg.int_, "to")]),
        (CONF_ON_PAIR_REFUSED, [(cg.std_string, "mac")]),
    )
    if any(config.get(key) for key, _ in host_events):
        cg.add_define("USE_BLE_KB_HOST_EVENTS")
    for key, args in host_events:
        for conf in config.get(key, []):
            trigger = cg.new_Pvariable(conf[automation.CONF_TRIGGER_ID], var)
            await automation.build_automation(trigger, args, conf)

    try:
        from esphome.components.esp32 import include_builtin_idf_component
        include_builtin_idf_component("bt")
        include_builtin_idf_component("nvs_flash")
    except ImportError:
        pass

    _bluetooth_logs(config)

    idf = _idf_version()
    if idf is not None and any(lo <= idf and (hi is None or idf < hi) for lo, hi in SMP_KEY_WIPE):
        cg.add_define("USE_BLE_KB_SMP_KEY_GUARD")
        for symbol in SMP_KEY_GUARD_WRAPS:
            cg.add_build_flag(f"-Wl,--wrap={symbol}")
            # The wrappers live in libsrc.a, which is scanned before the IDF libraries.
            cg.add_build_flag(f"-Wl,--undefined=__wrap_{symbol}")