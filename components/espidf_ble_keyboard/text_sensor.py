import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import text_sensor
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC

from . import EspidfBleKeyboard

DEPENDENCIES = ["espidf_ble_keyboard"]

CONF_KEYBOARD_ID = "keyboard_id"
CONF_TYPE = "type"

TYPE_HIDDEN_BUTTONS = "hidden_buttons"
TYPE_HOST_MAC = "host_mac"
# The two per-host remote behaviours, so the Lovelace cards can mirror what the
# web remote does. They can't read the device's REST API reliably (a dashboard
# served over https blocks the plain-http fetch as mixed content), so the lists
# reach them as entity state instead.
TYPE_HOLD_BUTTONS = "hold_buttons"
TYPE_REPEAT_BUTTONS = "repeat_buttons"
# Which remote style the active host is set to, for the same reason: the id is
# on the /hosts response the card already polls, but that fetch is what https
# blocks. Empty state = the host uses the default style.
TYPE_REMOTE_STYLE = "remote_style"
# The values an ["lcd",…] panel in a remote style shows, as compact JSON —
# again because the card cannot fetch /status over https. Clamped to the 255
# characters a Home Assistant state holds, dropping whole entries so what does
# arrive always parses.
TYPE_LCD = "lcd"
# What the drawn host calls its spare keys in Host Actions, as JSON — for the
# remote card's spare keys that the style leaves without a label of their own.
# Clamped to 255 characters by whole names, like the panel values.
TYPE_KEY_NAMES = "key_names"

# Diagnostic by default: every one of these carries machine-readable state for
# the Lovelace cards, not something to read on the device page. That keeps them
# out of the main entity list (and out of auto-generated dashboards) and folds
# them into the collapsed Diagnostic section instead — which matters because a
# repeat list is a long comma-separated string that otherwise runs across the
# integration screen. Override with `entity_category:` if you want one promoted.
CONFIG_SCHEMA = text_sensor.text_sensor_schema(
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
).extend(
    {
        cv.Required(CONF_KEYBOARD_ID): cv.use_id(EspidfBleKeyboard),
        cv.Optional(CONF_TYPE, default=TYPE_HIDDEN_BUTTONS): cv.one_of(
            TYPE_HIDDEN_BUTTONS,
            TYPE_HOST_MAC,
            TYPE_HOLD_BUTTONS,
            TYPE_REPEAT_BUTTONS,
            TYPE_REMOTE_STYLE,
            TYPE_LCD,
            TYPE_KEY_NAMES,
            lower=True,
        ),
    }
)


async def to_code(config):
    var = await text_sensor.new_text_sensor(config)
    parent = await cg.get_variable(config[CONF_KEYBOARD_ID])

    sensor_type = config.get(CONF_TYPE, TYPE_HIDDEN_BUTTONS)
    if sensor_type == TYPE_HOST_MAC:
        cg.add(parent.set_host_mac_sensor(var))
    elif sensor_type == TYPE_HOLD_BUTTONS:
        cg.add(parent.set_hold_sensor(var))
    elif sensor_type == TYPE_REPEAT_BUTTONS:
        cg.add(parent.set_repeat_sensor(var))
    elif sensor_type == TYPE_REMOTE_STYLE:
        cg.add(parent.set_remote_style_sensor(var))
    elif sensor_type == TYPE_LCD:
        cg.add(parent.set_lcd_sensor(var))
    elif sensor_type == TYPE_KEY_NAMES:
        # Built only into a config that declares one.
        cg.add_define("USE_BLE_KB_KEY_NAMES")
        cg.add(parent.set_key_names_sensor(var))
    else:
        cg.add(parent.set_hidden_sensor(var))
