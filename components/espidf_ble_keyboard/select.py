import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import select

from . import EspidfBleKeyboard, espidf_ble_keyboard_ns

DEPENDENCIES = ["espidf_ble_keyboard"]

CONF_KEYBOARD_ID = "keyboard_id"
CONF_TYPE = "type"

# The active host: one option per slot, named the way the host bar names it.
# Picking one switches to that host; a switch made anywhere else moves it.
TYPE_ACTIVE_HOST = "active_host"

EspidfBleKeyboardHostSelect = espidf_ble_keyboard_ns.class_(
    "EspidfBleKeyboardHostSelect", select.Select, cg.Component
)

CONFIG_SCHEMA = (
    select.select_schema(EspidfBleKeyboardHostSelect, icon="mdi:monitor-multiple")
    .extend(
        {
            cv.Required(CONF_KEYBOARD_ID): cv.use_id(EspidfBleKeyboard),
            cv.Optional(CONF_TYPE, default=TYPE_ACTIVE_HOST): cv.one_of(TYPE_ACTIVE_HOST, lower=True),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    # The options are the host bar's names, which host_label() works out on the
    # device, so the select sets them itself at setup.
    # The select follows switches through the keyboard's host events, which are
    # only built when something uses them.
    cg.add_define("USE_BLE_KB_HOST_EVENTS")
    var = await select.new_select(config, options=[])
    await cg.register_component(var, config)
    parent = await cg.get_variable(config[CONF_KEYBOARD_ID])
    cg.add(var.set_parent(parent))
