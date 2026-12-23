/**
 * BLE Keyboard Control Card for Home Assistant
 *
 * A custom Lovelace card that provides a full on-screen QWERTY keyboard
 * for the ESPHome BLE Keyboard component.
 *
 * Installation:
 *   1. Copy this file to your HA config/www/ folder.
 *   2. Add the resource in HA:
 *        Settings -> Dashboards -> Resources -> Add Resource
 *        URL: /local/keyboard-card.js   Type: JavaScript Module
 *   3. Add ESPHome services to your device YAML (see README).
 *   4. Add the card to a dashboard via the UI or YAML.
 *
 * Card YAML:
 *   type: custom:ble-keyboard-card
 *   device: bluetooth_keyboard    # your ESPHome device name
 *   # peer_hosts:                 # add a linked keyboard's hosts to the switcher
 *   #   - peer: bedroom
 *   #     slots: 2               # a count, or '1-3, 5' like host_slots
 *   #     names: [Bed TV, Bed PC]
 *   #     label: Bedroom
 *   #                             # (with host_slots: 0 the card drives only these)
 *   # Optional overrides:
 *   # name: My Keyboard            # card title (default "BLE Keyboard")
 *   # show_fkeys: true             # show F1-F12 row (default true)
 *   # layout: us                    # keyboard layout: us (default), uk, or de
 *   #                                 NOTE: should match the ESP's keyboard_layout YAML option
 *   # host_slots: 4                # show host switcher (needs >1; default 0 = hidden)
 *   #                             # or pick the hosts: '1-3, 5, 7-10'
 *   # host_names:                   # custom names for each host slot (optional)
 *   #   - TV
 *   #   - Phone
 *   # active_host_entity: sensor.bluetooth_keyboard_active_host  # (auto-detected)
 *   # caps_lock_entity: binary_sensor.bluetooth_keyboard_caps_lock  # (auto-detected)
 *   # show_mac: true               # show the active host's MAC address (default true)
 *   # show_forget_host: true       # Forget button beside the switcher (default false)
 *   # host_url: http://192.168.1.50  # ESP address (auto-detected from HA)
 *
 * Full example with overrides:
 *   type: custom:ble-keyboard-card
 *   device: bluetooth_keyboard
 *   name: Living Room Keyboard
 *   show_fkeys: false
 *   layout: uk
 *   host_slots: 4
 *   host_names:
 *     - TV
 *     - Phone
 *     - Laptop
 *     - Tablet
 *   active_host_entity: sensor.bluetooth_keyboard_active_host
 *   show_mac: true
 */

// Which build of this file the browser actually loaded, read from the ?v= its
// importer wrote rather than from a constant that has to be remembered at
// release. Printed because "did my update land?" is otherwise only answerable
// by fetching the served file and reading it; also on the card element as
// data-version for anyone already in the inspector.
const CARD_VER = new URL(import.meta.url).searchParams.get('v') || 'unversioned';
console.info(`%c BLE Keyboard %c ${CARD_VER} `,
  'background:#0b6;color:#fff;border-radius:3px 0 0 3px', 'background:#333;color:#fff;border-radius:0 3px 3px 0');

// Keyboard layouts — each key: { label, shiftLabel?, type, char?, shiftChar?, keycode?, mod?, flex? }
// To add a layout: append an entry below. The matching ASCII/Unicode tables on
// the ESP side (components/espidf_ble_keyboard/keyboard_layouts.cpp) translate
// what the card sends via send_string into the correct HID keycodes for the host.
const LAYOUTS = {
us: { name: 'English (US)', ROWS: [
  // F-key row
  [
    { label: 'Esc', type: 'special', keycode: 0x29, flex: 1.2 },
    { label: 'F1', type: 'special', keycode: 0x3A },
    { label: 'F2', type: 'special', keycode: 0x3B },
    { label: 'F3', type: 'special', keycode: 0x3C },
    { label: 'F4', type: 'special', keycode: 0x3D },
    { label: 'F5', type: 'special', keycode: 0x3E },
    { label: 'F6', type: 'special', keycode: 0x3F },
    { label: 'F7', type: 'special', keycode: 0x40 },
    { label: 'F8', type: 'special', keycode: 0x41 },
    { label: 'F9', type: 'special', keycode: 0x42 },
    { label: 'F10', type: 'special', keycode: 0x43 },
    { label: 'F11', type: 'special', keycode: 0x44 },
    { label: 'F12', type: 'special', keycode: 0x45 },
  ],
  // Number row
  [
    { label: '`', shiftLabel: '~', type: 'char', char: '`', shiftChar: '~' },
    { label: '1', shiftLabel: '!', type: 'char', char: '1', shiftChar: '!' },
    { label: '2', shiftLabel: '@', type: 'char', char: '2', shiftChar: '@' },
    { label: '3', shiftLabel: '#', type: 'char', char: '3', shiftChar: '#' },
    { label: '4', shiftLabel: '$', type: 'char', char: '4', shiftChar: '$' },
    { label: '5', shiftLabel: '%', type: 'char', char: '5', shiftChar: '%' },
    { label: '6', shiftLabel: '^', type: 'char', char: '6', shiftChar: '^' },
    { label: '7', shiftLabel: '&', type: 'char', char: '7', shiftChar: '&' },
    { label: '8', shiftLabel: '*', type: 'char', char: '8', shiftChar: '*' },
    { label: '9', shiftLabel: '(', type: 'char', char: '9', shiftChar: '(' },
    { label: '0', shiftLabel: ')', type: 'char', char: '0', shiftChar: ')' },
    { label: '-', shiftLabel: '_', type: 'char', char: '-', shiftChar: '_' },
    { label: '=', shiftLabel: '+', type: 'char', char: '=', shiftChar: '+' },
    { label: 'Bksp', type: 'special', keycode: 0x2A, flex: 1.5 },
  ],
  // QWERTY row
  [
    { label: 'Tab', type: 'special', keycode: 0x2B, flex: 1.3 },
    { label: 'q', shiftLabel: 'Q', type: 'char', char: 'q', shiftChar: 'Q' },
    { label: 'w', shiftLabel: 'W', type: 'char', char: 'w', shiftChar: 'W' },
    { label: 'e', shiftLabel: 'E', type: 'char', char: 'e', shiftChar: 'E' },
    { label: 'r', shiftLabel: 'R', type: 'char', char: 'r', shiftChar: 'R' },
    { label: 't', shiftLabel: 'T', type: 'char', char: 't', shiftChar: 'T' },
    { label: 'y', shiftLabel: 'Y', type: 'char', char: 'y', shiftChar: 'Y' },
    { label: 'u', shiftLabel: 'U', type: 'char', char: 'u', shiftChar: 'U' },
    { label: 'i', shiftLabel: 'I', type: 'char', char: 'i', shiftChar: 'I' },
    { label: 'o', shiftLabel: 'O', type: 'char', char: 'o', shiftChar: 'O' },
    { label: 'p', shiftLabel: 'P', type: 'char', char: 'p', shiftChar: 'P' },
    { label: '[', shiftLabel: '{', type: 'char', char: '[', shiftChar: '{' },
    { label: ']', shiftLabel: '}', type: 'char', char: ']', shiftChar: '}' },
    { label: '\\', shiftLabel: '|', type: 'char', char: '\\', shiftChar: '|' },
  ],
  // Home row
  [
    { label: 'Caps', type: 'caps', keycode: 0x39, flex: 1.5 },
    { label: 'a', shiftLabel: 'A', type: 'char', char: 'a', shiftChar: 'A' },
    { label: 's', shiftLabel: 'S', type: 'char', char: 's', shiftChar: 'S' },
    { label: 'd', shiftLabel: 'D', type: 'char', char: 'd', shiftChar: 'D' },
    { label: 'f', shiftLabel: 'F', type: 'char', char: 'f', shiftChar: 'F' },
    { label: 'g', shiftLabel: 'G', type: 'char', char: 'g', shiftChar: 'G' },
    { label: 'h', shiftLabel: 'H', type: 'char', char: 'h', shiftChar: 'H' },
    { label: 'j', shiftLabel: 'J', type: 'char', char: 'j', shiftChar: 'J' },
    { label: 'k', shiftLabel: 'K', type: 'char', char: 'k', shiftChar: 'K' },
    { label: 'l', shiftLabel: 'L', type: 'char', char: 'l', shiftChar: 'L' },
    { label: ';', shiftLabel: ':', type: 'char', char: ';', shiftChar: ':' },
    { label: "'", shiftLabel: '"', type: 'char', char: "'", shiftChar: '"' },
    { label: 'Enter', type: 'special', keycode: 0x28, flex: 1.8 },
  ],
  // Shift row
  [
    { label: 'Shift', type: 'modifier', mod: 'shift', bit: 0x02, flex: 2 },
    { label: 'z', shiftLabel: 'Z', type: 'char', char: 'z', shiftChar: 'Z' },
    { label: 'x', shiftLabel: 'X', type: 'char', char: 'x', shiftChar: 'X' },
    { label: 'c', shiftLabel: 'C', type: 'char', char: 'c', shiftChar: 'C' },
    { label: 'v', shiftLabel: 'V', type: 'char', char: 'v', shiftChar: 'V' },
    { label: 'b', shiftLabel: 'B', type: 'char', char: 'b', shiftChar: 'B' },
    { label: 'n', shiftLabel: 'N', type: 'char', char: 'n', shiftChar: 'N' },
    { label: 'm', shiftLabel: 'M', type: 'char', char: 'm', shiftChar: 'M' },
    { label: ',', shiftLabel: '<', type: 'char', char: ',', shiftChar: '<' },
    { label: '.', shiftLabel: '>', type: 'char', char: '.', shiftChar: '>' },
    { label: '/', shiftLabel: '?', type: 'char', char: '/', shiftChar: '?' },
    { label: 'Shift R', type: 'modifier', mod: 'rshift', bit: 0x20, flex: 2 },
  ],
  // Bottom row
  [
    { label: 'Ctrl', type: 'modifier', mod: 'ctrl', bit: 0x01, flex: 1.2 },
    { label: 'Win', type: 'modifier', mod: 'win', bit: 0x08, flex: 1.2 },
    { label: 'Alt', type: 'modifier', mod: 'alt', bit: 0x04, flex: 1.2 },
    { label: '', type: 'char', char: ' ', shiftChar: ' ', flex: 6 },
    { label: 'Alt R', type: 'modifier', mod: 'altgr', bit: 0x40, flex: 1.2 },
    { label: 'Del', type: 'special', keycode: 0x4C, flex: 1.2 },
    { label: '\u2190', type: 'special', keycode: 0x50 },
    { label: '\u2191', type: 'special', keycode: 0x52 },
    { label: '\u2193', type: 'special', keycode: 0x51 },
    { label: '\u2192', type: 'special', keycode: 0x4F },
  ],
]},
uk: { name: 'English (UK)', ROWS: [
  // F-key row
  [
    { label: 'Esc', type: 'special', keycode: 0x29, flex: 1.2 },
    { label: 'F1', type: 'special', keycode: 0x3A },
    { label: 'F2', type: 'special', keycode: 0x3B },
    { label: 'F3', type: 'special', keycode: 0x3C },
    { label: 'F4', type: 'special', keycode: 0x3D },
    { label: 'F5', type: 'special', keycode: 0x3E },
    { label: 'F6', type: 'special', keycode: 0x3F },
    { label: 'F7', type: 'special', keycode: 0x40 },
    { label: 'F8', type: 'special', keycode: 0x41 },
    { label: 'F9', type: 'special', keycode: 0x42 },
    { label: 'F10', type: 'special', keycode: 0x43 },
    { label: 'F11', type: 'special', keycode: 0x44 },
    { label: 'F12', type: 'special', keycode: 0x45 },
  ],
  // Number row \u2014 UK: Shift+2 = ", Shift+3 = \u00a3 (GBP), Shift+` = \u00ac (negate)
  [
    { label: '`', shiftLabel: '\u00ac', type: 'char', char: '`', shiftChar: '\u00ac' },
    { label: '1', shiftLabel: '!', type: 'char', char: '1', shiftChar: '!' },
    { label: '2', shiftLabel: '"', type: 'char', char: '2', shiftChar: '"' },
    { label: '3', shiftLabel: '\u00a3', type: 'char', char: '3', shiftChar: '\u00a3' },
    { label: '4', shiftLabel: '$', type: 'char', char: '4', shiftChar: '$' },
    { label: '5', shiftLabel: '%', type: 'char', char: '5', shiftChar: '%' },
    { label: '6', shiftLabel: '^', type: 'char', char: '6', shiftChar: '^' },
    { label: '7', shiftLabel: '&', type: 'char', char: '7', shiftChar: '&' },
    { label: '8', shiftLabel: '*', type: 'char', char: '8', shiftChar: '*' },
    { label: '9', shiftLabel: '(', type: 'char', char: '9', shiftChar: '(' },
    { label: '0', shiftLabel: ')', type: 'char', char: '0', shiftChar: ')' },
    { label: '-', shiftLabel: '_', type: 'char', char: '-', shiftChar: '_' },
    { label: '=', shiftLabel: '+', type: 'char', char: '=', shiftChar: '+' },
    { label: 'Bksp', type: 'special', keycode: 0x2A, flex: 1.5 },
  ],
  // QWERTY row \u2014 UK: ends with top portion of L-Enter (sends same Enter keycode)
  [
    { label: 'Tab', type: 'special', keycode: 0x2B, flex: 1.5 },
    { label: 'q', shiftLabel: 'Q', type: 'char', char: 'q', shiftChar: 'Q' },
    { label: 'w', shiftLabel: 'W', type: 'char', char: 'w', shiftChar: 'W' },
    { label: 'e', shiftLabel: 'E', type: 'char', char: 'e', shiftChar: 'E' },
    { label: 'r', shiftLabel: 'R', type: 'char', char: 'r', shiftChar: 'R' },
    { label: 't', shiftLabel: 'T', type: 'char', char: 't', shiftChar: 'T' },
    { label: 'y', shiftLabel: 'Y', type: 'char', char: 'y', shiftChar: 'Y' },
    { label: 'u', shiftLabel: 'U', type: 'char', char: 'u', shiftChar: 'U' },
    { label: 'i', shiftLabel: 'I', type: 'char', char: 'i', shiftChar: 'I' },
    { label: 'o', shiftLabel: 'O', type: 'char', char: 'o', shiftChar: 'O' },
    { label: 'p', shiftLabel: 'P', type: 'char', char: 'p', shiftChar: 'P' },
    { label: '[', shiftLabel: '{', type: 'char', char: '[', shiftChar: '{' },
    { label: ']', shiftLabel: '}', type: 'char', char: ']', shiftChar: '}' },
    { label: 'Enter', type: 'special', keycode: 0x28, flex: 1.25, cls: 'kb-l-top' },
  ],
  // Home row \u2014 UK adds #/~ between '@ and Enter; Shift+' = @
  [
    { label: 'Caps', type: 'caps', keycode: 0x39, flex: 1.5 },
    { label: 'a', shiftLabel: 'A', type: 'char', char: 'a', shiftChar: 'A' },
    { label: 's', shiftLabel: 'S', type: 'char', char: 's', shiftChar: 'S' },
    { label: 'd', shiftLabel: 'D', type: 'char', char: 'd', shiftChar: 'D' },
    { label: 'f', shiftLabel: 'F', type: 'char', char: 'f', shiftChar: 'F' },
    { label: 'g', shiftLabel: 'G', type: 'char', char: 'g', shiftChar: 'G' },
    { label: 'h', shiftLabel: 'H', type: 'char', char: 'h', shiftChar: 'H' },
    { label: 'j', shiftLabel: 'J', type: 'char', char: 'j', shiftChar: 'J' },
    { label: 'k', shiftLabel: 'K', type: 'char', char: 'k', shiftChar: 'K' },
    { label: 'l', shiftLabel: 'L', type: 'char', char: 'l', shiftChar: 'L' },
    { label: ';', shiftLabel: ':', type: 'char', char: ';', shiftChar: ':' },
    { label: "'", shiftLabel: '@', type: 'char', char: "'", shiftChar: '@' },
    { label: '#', shiftLabel: '~', type: 'char', char: '#', shiftChar: '~' },
    { label: 'Enter', type: 'special', keycode: 0x28, flex: 1.75, cls: 'kb-l-bot' },
  ],
  // Shift row \u2014 UK adds the ISO \| key between LShift and Z; narrower LShift, wider RShift
  [
    { label: 'Shift', type: 'modifier', mod: 'shift', bit: 0x02, flex: 1.25 },
    { label: '\\', shiftLabel: '|', type: 'char', char: '\\', shiftChar: '|' },
    { label: 'z', shiftLabel: 'Z', type: 'char', char: 'z', shiftChar: 'Z' },
    { label: 'x', shiftLabel: 'X', type: 'char', char: 'x', shiftChar: 'X' },
    { label: 'c', shiftLabel: 'C', type: 'char', char: 'c', shiftChar: 'C' },
    { label: 'v', shiftLabel: 'V', type: 'char', char: 'v', shiftChar: 'V' },
    { label: 'b', shiftLabel: 'B', type: 'char', char: 'b', shiftChar: 'B' },
    { label: 'n', shiftLabel: 'N', type: 'char', char: 'n', shiftChar: 'N' },
    { label: 'm', shiftLabel: 'M', type: 'char', char: 'm', shiftChar: 'M' },
    { label: ',', shiftLabel: '<', type: 'char', char: ',', shiftChar: '<' },
    { label: '.', shiftLabel: '>', type: 'char', char: '.', shiftChar: '>' },
    { label: '/', shiftLabel: '?', type: 'char', char: '/', shiftChar: '?' },
    { label: 'Shift R', type: 'modifier', mod: 'rshift', bit: 0x20, flex: 2.75 },
  ],
  // Bottom row
  [
    { label: 'Ctrl', type: 'modifier', mod: 'ctrl', bit: 0x01, flex: 1.2 },
    { label: 'Win', type: 'modifier', mod: 'win', bit: 0x08, flex: 1.2 },
    { label: 'Alt', type: 'modifier', mod: 'alt', bit: 0x04, flex: 1.2 },
    { label: '', type: 'char', char: ' ', shiftChar: ' ', flex: 6 },
    { label: 'Alt R', type: 'modifier', mod: 'altgr', bit: 0x40, flex: 1.2 },
    { label: 'Del', type: 'special', keycode: 0x4C, flex: 1.2 },
    { label: '\u2190', type: 'special', keycode: 0x50 },
    { label: '\u2191', type: 'special', keycode: 0x52 },
    { label: '\u2193', type: 'special', keycode: 0x51 },
    { label: '\u2192', type: 'special', keycode: 0x4F },
  ],
]},
de: { name: 'German (QWERTZ)', ROWS: [
  // F-key row
  [
    { label: 'Esc', type: 'special', keycode: 0x29, flex: 1.2 },
    { label: 'F1', type: 'special', keycode: 0x3A },
    { label: 'F2', type: 'special', keycode: 0x3B },
    { label: 'F3', type: 'special', keycode: 0x3C },
    { label: 'F4', type: 'special', keycode: 0x3D },
    { label: 'F5', type: 'special', keycode: 0x3E },
    { label: 'F6', type: 'special', keycode: 0x3F },
    { label: 'F7', type: 'special', keycode: 0x40 },
    { label: 'F8', type: 'special', keycode: 0x41 },
    { label: 'F9', type: 'special', keycode: 0x42 },
    { label: 'F10', type: 'special', keycode: 0x43 },
    { label: 'F11', type: 'special', keycode: 0x44 },
    { label: 'F12', type: 'special', keycode: 0x45 },
  ],
  // Number row \u2014 DE: ^/\u00b0, Shift+2=", Shift+3=\u00a7, Shift+6=&, Shift+7=/, ... \u00df/?, \u00b4/`
  [
    { label: '^', shiftLabel: '\u00b0', type: 'char', char: '^', shiftChar: '\u00b0' },
    { label: '1', shiftLabel: '!', type: 'char', char: '1', shiftChar: '!' },
    { label: '2', shiftLabel: '"', type: 'char', char: '2', shiftChar: '"', altgrLabel: '\u00b2' },
    { label: '3', shiftLabel: '\u00a7', type: 'char', char: '3', shiftChar: '\u00a7', altgrLabel: '\u00b3' },
    { label: '4', shiftLabel: '$', type: 'char', char: '4', shiftChar: '$' },
    { label: '5', shiftLabel: '%', type: 'char', char: '5', shiftChar: '%' },
    { label: '6', shiftLabel: '&', type: 'char', char: '6', shiftChar: '&' },
    { label: '7', shiftLabel: '/', type: 'char', char: '7', shiftChar: '/', altgrLabel: '{' },
    { label: '8', shiftLabel: '(', type: 'char', char: '8', shiftChar: '(', altgrLabel: '[' },
    { label: '9', shiftLabel: ')', type: 'char', char: '9', shiftChar: ')', altgrLabel: ']' },
    { label: '0', shiftLabel: '=', type: 'char', char: '0', shiftChar: '=', altgrLabel: '}' },
    { label: '\u00df', shiftLabel: '?', type: 'char', char: '\u00df', shiftChar: '?', altgrLabel: '\\' },
    { label: '\u00b4', shiftLabel: '`', type: 'char', char: '\u00b4', shiftChar: '`' },
    { label: 'Bksp', type: 'special', keycode: 0x2A, flex: 1.5 },
  ],
  // QWERTZ row \u2014 DE: z/y swapped, \u00fc/\u00dc, +/* at end
  [
    { label: 'Tab', type: 'special', keycode: 0x2B, flex: 1.5 },
    { label: 'q', shiftLabel: 'Q', type: 'char', char: 'q', shiftChar: 'Q', altgrLabel: '@' },
    { label: 'w', shiftLabel: 'W', type: 'char', char: 'w', shiftChar: 'W' },
    { label: 'e', shiftLabel: 'E', type: 'char', char: 'e', shiftChar: 'E', altgrLabel: '\u20ac' },
    { label: 'r', shiftLabel: 'R', type: 'char', char: 'r', shiftChar: 'R' },
    { label: 't', shiftLabel: 'T', type: 'char', char: 't', shiftChar: 'T' },
    { label: 'z', shiftLabel: 'Z', type: 'char', char: 'z', shiftChar: 'Z' },
    { label: 'u', shiftLabel: 'U', type: 'char', char: 'u', shiftChar: 'U' },
    { label: 'i', shiftLabel: 'I', type: 'char', char: 'i', shiftChar: 'I' },
    { label: 'o', shiftLabel: 'O', type: 'char', char: 'o', shiftChar: 'O' },
    { label: 'p', shiftLabel: 'P', type: 'char', char: 'p', shiftChar: 'P' },
    { label: '\u00fc', shiftLabel: '\u00dc', type: 'char', char: '\u00fc', shiftChar: '\u00dc' },
    { label: '+', shiftLabel: '*', type: 'char', char: '+', shiftChar: '*', altgrLabel: '~' },
    { label: 'Enter', type: 'special', keycode: 0x28, flex: 1.25, cls: 'kb-l-top' },
  ],
  // Home row \u2014 DE: \u00f6, \u00e4, # at end
  [
    { label: 'Caps', type: 'caps', keycode: 0x39, flex: 1.5 },
    { label: 'a', shiftLabel: 'A', type: 'char', char: 'a', shiftChar: 'A' },
    { label: 's', shiftLabel: 'S', type: 'char', char: 's', shiftChar: 'S' },
    { label: 'd', shiftLabel: 'D', type: 'char', char: 'd', shiftChar: 'D' },
    { label: 'f', shiftLabel: 'F', type: 'char', char: 'f', shiftChar: 'F' },
    { label: 'g', shiftLabel: 'G', type: 'char', char: 'g', shiftChar: 'G' },
    { label: 'h', shiftLabel: 'H', type: 'char', char: 'h', shiftChar: 'H' },
    { label: 'j', shiftLabel: 'J', type: 'char', char: 'j', shiftChar: 'J' },
    { label: 'k', shiftLabel: 'K', type: 'char', char: 'k', shiftChar: 'K' },
    { label: 'l', shiftLabel: 'L', type: 'char', char: 'l', shiftChar: 'L' },
    { label: '\u00f6', shiftLabel: '\u00d6', type: 'char', char: '\u00f6', shiftChar: '\u00d6' },
    { label: '\u00e4', shiftLabel: '\u00c4', type: 'char', char: '\u00e4', shiftChar: '\u00c4' },
    { label: '#', shiftLabel: "'", type: 'char', char: '#', shiftChar: "'" },
    { label: 'Enter', type: 'special', keycode: 0x28, flex: 1.75, cls: 'kb-l-bot' },
  ],
  // Shift row \u2014 DE: ISO key <|>, y/z swapped (y here)
  [
    { label: 'Shift', type: 'modifier', mod: 'shift', bit: 0x02, flex: 1.25 },
    { label: '<', shiftLabel: '>', type: 'char', char: '<', shiftChar: '>', altgrLabel: '|' },
    { label: 'y', shiftLabel: 'Y', type: 'char', char: 'y', shiftChar: 'Y' },
    { label: 'x', shiftLabel: 'X', type: 'char', char: 'x', shiftChar: 'X' },
    { label: 'c', shiftLabel: 'C', type: 'char', char: 'c', shiftChar: 'C' },
    { label: 'v', shiftLabel: 'V', type: 'char', char: 'v', shiftChar: 'V' },
    { label: 'b', shiftLabel: 'B', type: 'char', char: 'b', shiftChar: 'B' },
    { label: 'n', shiftLabel: 'N', type: 'char', char: 'n', shiftChar: 'N' },
    { label: 'm', shiftLabel: 'M', type: 'char', char: 'm', shiftChar: 'M', altgrLabel: 'µ' },
    { label: ',', shiftLabel: ';', type: 'char', char: ',', shiftChar: ';' },
    { label: '.', shiftLabel: ':', type: 'char', char: '.', shiftChar: ':' },
    { label: '-', shiftLabel: '_', type: 'char', char: '-', shiftChar: '_' },
    { label: 'Shift R', type: 'modifier', mod: 'rshift', bit: 0x20, flex: 2.75 },
  ],
  // Bottom row \u2014 DE labels: Strg (Ctrl), AltGr, Entf (Del)
  [
    { label: 'Strg', type: 'modifier', mod: 'ctrl', bit: 0x01, flex: 1.2 },
    { label: 'Win', type: 'modifier', mod: 'win', bit: 0x08, flex: 1.2 },
    { label: 'Alt', type: 'modifier', mod: 'alt', bit: 0x04, flex: 1.2 },
    { label: '', type: 'char', char: ' ', shiftChar: ' ', flex: 6 },
    { label: 'AltGr', type: 'modifier', mod: 'altgr', bit: 0x40, flex: 1.2 },
    { label: 'Entf', type: 'special', keycode: 0x4C, flex: 1.2 },
    { label: '\u2190', type: 'special', keycode: 0x50 },
    { label: '\u2191', type: 'special', keycode: 0x52 },
    { label: '\u2193', type: 'special', keycode: 0x51 },
    { label: '\u2192', type: 'special', keycode: 0x4F },
  ],
]},
be: { name: 'Belgian (AZERTY)', ROWS: [
  // F-key row
  [
    { label: 'Esc', type: 'special', keycode: 0x29, flex: 1.2 },
    { label: 'F1', type: 'special', keycode: 0x3A },
    { label: 'F2', type: 'special', keycode: 0x3B },
    { label: 'F3', type: 'special', keycode: 0x3C },
    { label: 'F4', type: 'special', keycode: 0x3D },
    { label: 'F5', type: 'special', keycode: 0x3E },
    { label: 'F6', type: 'special', keycode: 0x3F },
    { label: 'F7', type: 'special', keycode: 0x40 },
    { label: 'F8', type: 'special', keycode: 0x41 },
    { label: 'F9', type: 'special', keycode: 0x42 },
    { label: 'F10', type: 'special', keycode: 0x43 },
    { label: 'F11', type: 'special', keycode: 0x44 },
    { label: 'F12', type: 'special', keycode: 0x45 },
  ],
  // Number row \u2014 BE: \u00b2/\u00b3, unshifted gives & \u00e9 " ' ( \u00a7 \u00e8 ! \u00e7 \u00e0
  [
    { label: '\u00b2', shiftLabel: '\u00b3', type: 'char', char: '\u00b2', shiftChar: '\u00b3' },
    { label: '&', shiftLabel: '1', type: 'char', char: '&', shiftChar: '1', altgrLabel: '|' },
    { label: '\u00e9', shiftLabel: '2', type: 'char', char: '\u00e9', shiftChar: '2', altgrLabel: '@' },
    { label: '"', shiftLabel: '3', type: 'char', char: '"', shiftChar: '3', altgrLabel: '#' },
    { label: "'", shiftLabel: '4', type: 'char', char: "'", shiftChar: '4' },
    { label: '(', shiftLabel: '5', type: 'char', char: '(', shiftChar: '5' },
    { label: '\u00a7', shiftLabel: '6', type: 'char', char: '\u00a7', shiftChar: '6', altgrLabel: '^' },
    { label: '\u00e8', shiftLabel: '7', type: 'char', char: '\u00e8', shiftChar: '7' },
    { label: '!', shiftLabel: '8', type: 'char', char: '!', shiftChar: '8' },
    { label: '\u00e7', shiftLabel: '9', type: 'char', char: '\u00e7', shiftChar: '9', altgrLabel: '{' },
    { label: '\u00e0', shiftLabel: '0', type: 'char', char: '\u00e0', shiftChar: '0', altgrLabel: '}' },
    { label: ')', shiftLabel: '\u00b0', type: 'char', char: ')', shiftChar: '\u00b0' },
    { label: '-', shiftLabel: '_', type: 'char', char: '-', shiftChar: '_' },
    { label: 'Bksp', type: 'special', keycode: 0x2A, flex: 1.5 },
  ],
  // AZERTY row \u2014 BE: top row is a z e r t y u i o p ^ $
  [
    { label: 'Tab', type: 'special', keycode: 0x2B, flex: 1.5 },
    { label: 'a', shiftLabel: 'A', type: 'char', char: 'a', shiftChar: 'A' },
    { label: 'z', shiftLabel: 'Z', type: 'char', char: 'z', shiftChar: 'Z' },
    { label: 'e', shiftLabel: 'E', type: 'char', char: 'e', shiftChar: 'E', altgrLabel: '\u20ac' },
    { label: 'r', shiftLabel: 'R', type: 'char', char: 'r', shiftChar: 'R' },
    { label: 't', shiftLabel: 'T', type: 'char', char: 't', shiftChar: 'T' },
    { label: 'y', shiftLabel: 'Y', type: 'char', char: 'y', shiftChar: 'Y' },
    { label: 'u', shiftLabel: 'U', type: 'char', char: 'u', shiftChar: 'U' },
    { label: 'i', shiftLabel: 'I', type: 'char', char: 'i', shiftChar: 'I' },
    { label: 'o', shiftLabel: 'O', type: 'char', char: 'o', shiftChar: 'O' },
    { label: 'p', shiftLabel: 'P', type: 'char', char: 'p', shiftChar: 'P' },
    { label: '^', shiftLabel: '\u00a8', type: 'char', char: '^', shiftChar: '\u00a8', altgrLabel: '[' },
    { label: '$', shiftLabel: '*', type: 'char', char: '$', shiftChar: '*', altgrLabel: ']' },
    { label: 'Enter', type: 'special', keycode: 0x28, flex: 1.25, cls: 'kb-l-top' },
  ],
  // Home row \u2014 BE: q s d f g h j k l m \u00f9 \u00b5
  [
    { label: 'Caps', type: 'caps', keycode: 0x39, flex: 1.5 },
    { label: 'q', shiftLabel: 'Q', type: 'char', char: 'q', shiftChar: 'Q' },
    { label: 's', shiftLabel: 'S', type: 'char', char: 's', shiftChar: 'S' },
    { label: 'd', shiftLabel: 'D', type: 'char', char: 'd', shiftChar: 'D' },
    { label: 'f', shiftLabel: 'F', type: 'char', char: 'f', shiftChar: 'F' },
    { label: 'g', shiftLabel: 'G', type: 'char', char: 'g', shiftChar: 'G' },
    { label: 'h', shiftLabel: 'H', type: 'char', char: 'h', shiftChar: 'H' },
    { label: 'j', shiftLabel: 'J', type: 'char', char: 'j', shiftChar: 'J' },
    { label: 'k', shiftLabel: 'K', type: 'char', char: 'k', shiftChar: 'K' },
    { label: 'l', shiftLabel: 'L', type: 'char', char: 'l', shiftChar: 'L' },
    { label: 'm', shiftLabel: 'M', type: 'char', char: 'm', shiftChar: 'M' },
    { label: '\u00f9', shiftLabel: '%', type: 'char', char: '\u00f9', shiftChar: '%' },
    { label: '\u00b5', shiftLabel: '\u00a3', type: 'char', char: '\u00b5', shiftChar: '\u00a3', altgrLabel: '`' },
    { label: 'Enter', type: 'special', keycode: 0x28, flex: 1.75, cls: 'kb-l-bot' },
  ],
  // Shift row \u2014 BE: ISO key <|>, w x c v b n , ; : =
  [
    { label: 'Shift', type: 'modifier', mod: 'shift', bit: 0x02, flex: 1.25 },
    { label: '<', shiftLabel: '>', type: 'char', char: '<', shiftChar: '>', altgrLabel: '\\' },
    { label: 'w', shiftLabel: 'W', type: 'char', char: 'w', shiftChar: 'W' },
    { label: 'x', shiftLabel: 'X', type: 'char', char: 'x', shiftChar: 'X' },
    { label: 'c', shiftLabel: 'C', type: 'char', char: 'c', shiftChar: 'C' },
    { label: 'v', shiftLabel: 'V', type: 'char', char: 'v', shiftChar: 'V' },
    { label: 'b', shiftLabel: 'B', type: 'char', char: 'b', shiftChar: 'B' },
    { label: 'n', shiftLabel: 'N', type: 'char', char: 'n', shiftChar: 'N' },
    { label: ',', shiftLabel: '?', type: 'char', char: ',', shiftChar: '?' },
    { label: ';', shiftLabel: '.', type: 'char', char: ';', shiftChar: '.' },
    { label: ':', shiftLabel: '/', type: 'char', char: ':', shiftChar: '/' },
    { label: '=', shiftLabel: '+', type: 'char', char: '=', shiftChar: '+' },
    { label: 'Shift R', type: 'modifier', mod: 'rshift', bit: 0x20, flex: 2.75 },
  ],
  // Bottom row \u2014 BE labels (French): AltGr, Suppr (Del)
  [
    { label: 'Ctrl', type: 'modifier', mod: 'ctrl', bit: 0x01, flex: 1.2 },
    { label: 'Win', type: 'modifier', mod: 'win', bit: 0x08, flex: 1.2 },
    { label: 'Alt', type: 'modifier', mod: 'alt', bit: 0x04, flex: 1.2 },
    { label: '', type: 'char', char: ' ', shiftChar: ' ', flex: 6 },
    { label: 'AltGr', type: 'modifier', mod: 'altgr', bit: 0x40, flex: 1.2 },
    { label: 'Suppr', type: 'special', keycode: 0x4C, flex: 1.2 },
    { label: '\u2190', type: 'special', keycode: 0x50 },
    { label: '\u2191', type: 'special', keycode: 0x52 },
    { label: '\u2193', type: 'special', keycode: 0x51 },
    { label: '\u2192', type: 'special', keycode: 0x4F },
  ],
]},
};

// Each character key's HID code, for Ctrl, Alt, Win and AltGr with it. The code
// names a place on the keyboard, whatever the layout prints there, so it comes
// from the key's place in its row: Ctrl+Z is the key right of T on a German
// keyboard. The fourth row's first is the key a US keyboard does not have, beside
// Shift.
const KEY_PLACES = [[], [0x35, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2D, 0x2E],
  [0x14, 0x1A, 0x08, 0x15, 0x17, 0x1C, 0x18, 0x0C, 0x12, 0x13, 0x2F, 0x30, 0x31],
  [0x04, 0x16, 0x07, 0x09, 0x0A, 0x0B, 0x0D, 0x0E, 0x0F, 0x33, 0x34, 0x32],
  [0x64, 0x1D, 0x1B, 0x06, 0x19, 0x05, 0x11, 0x10, 0x36, 0x37, 0x38], [0x2C]];
Object.values(LAYOUTS).forEach((layout) => layout.ROWS.forEach((row, r) => {
  const chars = row.filter((k) => k.type === 'char'), from = r === 4 ? KEY_PLACES[4].length - chars.length : 0;
  chars.forEach((k, i) => { k.keycode = KEY_PLACES[r][from + i]; });
}));

// Which hosts the switcher offers. A number is a count, as it always was — 4 is
// the first four — and a string picks them out by the numbers the switcher
// shows: "1-3, 5, 7-10" for a keyboard whose other slots are not worth a place
// on this card. What comes back is the device's own 0-based slots, in order and
// without repeats, so "1-3" is slots 0, 1 and 2.
function hostSlotList(spec) {
  const max = 10;   // MAX_HOST_SLOTS on the device
  if (typeof spec === 'number')
    return Array.from({ length: Math.max(0, Math.min(max, Math.floor(spec))) }, (_, i) => i);
  const picked = new Set();
  const take = (from, to) => {
    for (let n = Math.min(from, to); n <= Math.max(from, to); n++)
      if (n >= 1 && n <= max) picked.add(n - 1);
  };
  const parts = Array.isArray(spec) ? spec : typeof spec === 'string' ? spec.split(',') : [];
  for (const part of parts) {
    const m = String(part).trim().match(/^(\d+)\s*(?:-\s*(\d+))?$/);
    if (m) take(Number(m[1]), Number(m[2] === undefined ? m[1] : m[2]));
  }
  return [...picked].sort((a, b) => a - b);
}

// A key Caps Lock acts on: its shifted character is its own capital. The same
// test the device makes, so German ü counts and Belgian é (Shift gives 2)
// doesn't.
const capsKey = (k) => k.shiftChar !== k.char && k.shiftChar === k.char.toUpperCase();

// The typing box. Copied here from the device's own web page by
// tools/gen-remote-styles.mjs, so the Type or paste box types live as that
// page's does, and this file still stands alone for anyone installing it by
// hand. Change it in web_page.html and regenerate: whatever sits between the two
// marker lines is overwritten.
// >>> typeWire (generated)
function typeWire(input,send,ctl){
  // HID usages. Named keys by name; the rest by where the key is (code), which is
  // what a usage numbers anyway, so a shortcut needs no layout.
  const SPECIAL={Enter:0x28,Escape:0x29,Backspace:0x2A,Tab:0x2B,Insert:0x49,Home:0x4A,PageUp:0x4B,
    Delete:0x4C,End:0x4D,PageDown:0x4E,ArrowRight:0x4F,ArrowLeft:0x50,ArrowDown:0x51,ArrowUp:0x52};
  const CODES={Space:0x2C,Minus:0x2D,Equal:0x2E,BracketLeft:0x2F,BracketRight:0x30,Backslash:0x31,
    Semicolon:0x33,Quote:0x34,Backquote:0x35,Comma:0x36,Period:0x37,Slash:0x38,IntlBackslash:0x64};
  const usage=e=>{
    if(SPECIAL[e.key])return SPECIAL[e.key];
    const f=/^F([1-9]|1[0-2])$/.exec(e.key);if(f)return 0x39+(+f[1]);
    let m=/^Key([A-Z])$/.exec(e.code||'');if(m)return 0x04+m[1].charCodeAt(0)-65;
    m=/^Digit([0-9])$/.exec(e.code||'');if(m)return m[1]==='0'?0x27:0x1D+(+m[1]);
    return CODES[e.code]||0;
  };
  // What a character costs in a form-encoded body, so each piece of text stays
  // well inside what the keyboard takes in one request.
  const cost=ch=>ch===' '||/^[A-Za-z0-9*\-._]$/.test(ch)?1:3*new TextEncoder().encode(ch).length;
  // What the box held last time — all of it already on its way to the host.
  let last='',composing=false,live=true;
  input.value='';
  const q=[];let running=false,waits=0,badT=null;
  const hint=input.placeholder;
  function flag(){
    input.classList.add('tw-bad');
    clearTimeout(badT);badT=setTimeout(()=>input.classList.remove('tw-bad'),1500);
  }
  // Text typed while earlier text is still going joins it, so fast typing goes
  // in a few requests rather than one per letter.
  function push(op){
    const t=q[q.length-1];
    if(op.s!==undefined&&t&&t.s!==undefined&&!t.held===!op.held)t.s+=op.s;
    else q.push(op);
    if(!running)next();
  }
  function next(){
    const op=q[0];
    if(!op){running=false;return}
    running=true;
    let part=null,p;
    if(op.s!==undefined){
      let n=0;part='';
      for(const ch of op.s){if(n+cost(ch)>400&&part)break;part+=ch;n+=cost(ch)}
      p=send.text(part,waits>0);
    }else p=send.key(op.m,op.k);
    const done=()=>{
      // Whatever joined the text while this piece was out stays queued behind it.
      if(part!==null&&op.s.length>part.length)op.s=op.s.slice(part.length);
      else q.shift();
      // 35ms apart: the keyboard drops an identical string or key repeated within
      // 30ms, which the same letter typed twice would otherwise risk.
      setTimeout(next,35);
    };
    const fail=()=>{
      waits=0;flag();
      // Written text that didn't go goes back into the box, if nothing has been
      // written there since, rather than being lost — and the Enter or Tab sent
      // after it with it.
      if(op.held&&!input.value){
        input.value=q.filter(o=>o.held).map(o=>o.s).join('');
        q.length=0;running=false;return;
      }
      done();
    };
    Promise.resolve(p).then(r=>{
      // Still typing what it has. The same piece again shortly, for up to half a
      // minute, as the paste bar waits.
      if(r==='busy'&&++waits<=100){setTimeout(next,300);return}
      if(r==='busy'){fail();return}
      waits=0;done();
    },fail);
  }
  // The box's text, whole, and the box empty for the next.
  function flush(){
    const v=input.value;
    input.value='';
    if(v)push({s:v,held:true});
  }
  function reset(){input.value='';last='';input.classList.remove('tw-bad')}
  // Ticked, what is typed goes as it is typed. Unticked the box is written in
  // first — autocorrect's swaps made, a password checked — and goes whole with
  // Send, or with Enter or Tab, which follow it. Kept per browser.
  function setLive(on){
    live=on;
    if(ctl.go)ctl.go.hidden=on;
    input.enterKeyHint=on?'enter':'send';
    input.placeholder=on?hint:'Write, then Send';
    // A phone's own corrections help text that waits to be read over; typed
    // live, each one is a run of Backspaces on the host.
    input.spellcheck=!on;
    input.setAttribute('autocorrect',on?'off':'on');
  }
  if(ctl&&ctl.auto){
    let v=null;
    try{v=localStorage.getItem(ctl.store)}catch(e){}
    ctl.auto.checked=v===null?ctl.def!==false:v!=='0';
    setLive(ctl.auto.checked);
    ctl.auto.addEventListener('change',()=>{
      try{localStorage.setItem(ctl.store,ctl.auto.checked?'1':'0')}catch(e){}
      setLive(ctl.auto.checked);
      reset();
      input.focus();
    });
  }
  if(ctl&&ctl.go){
    // The box keeps the focus, and a phone its keyboard.
    ctl.go.addEventListener('mousedown',e=>e.preventDefault());
    ctl.go.addEventListener('click',()=>{flush();input.focus()});
  }
  input.addEventListener('compositionstart',()=>{composing=true});
  input.addEventListener('compositionend',()=>{composing=false});
  input.addEventListener('input',e=>{
    if(!live)return;
    const v=input.value;
    let i=0;const n=Math.min(v.length,last.length);
    while(i<n&&v.charCodeAt(i)===last.charCodeAt(i))i++;
    // Never between the two halves of an emoji: the host deletes characters.
    if(i>0&&/[\uD800-\uDBFF]/.test(last[i-1]))i--;
    const del=Array.from(last.slice(i)).length;
    for(let k=0;k<del;k++)push({m:0,k:0x2A});
    if(i<v.length)push({s:v.slice(i)});
    last=v;
    // A paste, or text dropped in, is typed and the box starts again, as after
    // Enter.
    if(!composing&&/^insertFrom(Paste|Drop)/.test(e.inputType||'')){input.value='';last='';return}
    // The host has the whole line, so a long one only needs its end on show.
    // Not mid-word on a phone: replacing the text would end what its keyboard is
    // composing.
    if(!composing&&v.length>200){input.value=Array.from(v).slice(-100).join('');last=input.value}
  });
  input.addEventListener('keydown',e=>{
    // An input method at work types through the box, Enter included — there it
    // picks a word rather than ending a line. So does a key still to be combined
    // with the next one (Dead).
    if(e.isComposing||e.keyCode===229||e.key==='Dead'||e.key==='Process')return;
    // Written first: every other key edits the box, as it would any box.
    if(!live){
      if(ctl&&ctl.liveOnly)return;   // its caller sends what is written
      if((e.key==='Enter'||e.key==='Tab')&&!e.ctrlKey&&!e.altKey&&!e.metaKey){
        e.preventDefault();
        flush();
        push({m:e.shiftKey?2:0,k:e.key==='Enter'?0x28:0x2B});
      }
      return;
    }
    const altGr=!!(e.getModifierState&&e.getModifierState('AltGraph'));
    // Paste is the one shortcut the box keeps: what it pastes is typed.
    if((e.ctrlKey||e.metaKey)&&!e.altKey&&e.code==='KeyV')return;
    if(e.shiftKey&&e.key==='Insert')return;
    let kc;
    if(e.key.length===1){
      // A character types through the box, unless Ctrl or Win makes it a
      // shortcut. AltGr reads as Ctrl+Alt on Windows and still types (@ on a
      // German keyboard), so it stays text.
      if(!(e.ctrlKey||e.metaKey)||altGr)return;
      kc=usage(e);
    }else if(e.key==='Backspace'){
      // With text in the box the deletion is seen as it happens. An empty box
      // has nothing to delete, so its Backspace goes from here.
      if(input.value)return;
      kc=0x2A;
    }else kc=usage(e);
    if(!kc)return;
    e.preventDefault();
    push({m:(e.ctrlKey&&!altGr?1:0)|(e.shiftKey?2:0)|(e.altKey&&!altGr?4:0)|(e.metaKey?8:0),k:kc});
    // A line ends with Enter, and a field with Tab: the box starts again.
    if(kc===0x28||kc===0x2B){input.value='';last=''}
  });
  return {reset,
    // The box shut: typed live it starts again, as the host has it all; written
    // and not sent, the text waits there for it to open again.
    leave(){if(live)reset();else input.classList.remove('tw-bad')}};
}
// <<< typeWire

class BleKeyboardCard extends HTMLElement {
  set hass(hass) {
    this._hass = hass;
    if (!this._initialized) {
      this._initialize();
    }
    // Track active host changes via HA sensor entity. The firmware publishes to
    // this sensor on every switch_host() path — HA service, the device's own web
    // UI, a physical button — so every card following it stays in step with the
    // others without polling.
    if (this._config && this._config.host_list.length > 1 && !this._peerName()) {
      const entity = this._config.active_host_entity
        || Object.keys(hass.states).find(eid =>
             eid.startsWith('sensor.') && eid.includes(this._config.device) && eid.endsWith('_active_host')
           );
      this._hasActiveHostEntity = !!(entity && hass.states[entity]);
      if (this._hasActiveHostEntity) {
        const val = parseInt(hass.states[entity].state, 10);
        if (!isNaN(val) && val !== this._activeSlot) {
          this._activeSlot = val;
          this._syncTargetToActive();
          this._updateHostDisplay();
        }
      }
    }
    this._followHostCaps(hass);
    // The registry of actions can arrive after the card does.
    this._syncForget();
  }

  // The host's own Caps Lock, from the keyboard's caps_lock binary sensor when
  // there is one: the Caps key lights and the letters relabel to match, and a
  // CAPS tag says so in the header. It belongs to this keyboard's host, so a
  // linked keyboard's host keeps the local toggle. A tap here is given a moment
  // for the host to answer before the sensor may overrule it.
  _followHostCaps(hass) {
    if (!this._config || !this._capsTag) return;
    const entity = this._peerName() ? null : (this._config.caps_lock_entity
      || Object.keys(hass.states).find(eid =>
           eid.startsWith('binary_sensor.') && eid.includes(this._config.device) && eid.endsWith('_caps_lock')));
    const st = entity && hass.states[entity] ? hass.states[entity].state : null;
    const on = st === 'on' ? true : st === 'off' ? false : null;
    this._capsTag.hidden = on !== true;
    if (on === null || on === this._capsLock || Date.now() - (this._capsTapAt || 0) < 2000) return;
    this._capsLock = on;
    if (this._capsBtn) this._capsBtn.classList.toggle('caps-active', on);
    this._updateKeyLabels();
  }

  setConfig(config) {
    if (!config.device) {
      throw new Error('Please define a "device" (your ESPHome device name)');
    }
    // Visible in the inspector without opening the console.
    this.setAttribute('data-version', CARD_VER);
    const layout = (config.layout || 'us').toLowerCase();
    this._config = {
      device: config.device,
      // Linked keyboards whose hosts this card can drive, each entry
      // [{peer, slots, names, label}]. Their hosts join the switcher after
      // this keyboard's own, and whichever host is selected is where everything
      // goes — as peer:<name>:<action>, through this keyboard. With
      // host_slots: 0 the card drives nothing but the keyboards listed here.
      peer_hosts: Array.isArray(config.peer_hosts) ? config.peer_hosts : [],
      name: config.name || null,
      show_fkeys: config.show_fkeys !== false,
      show_paste: config.show_paste !== false,
      layout: LAYOUTS[layout] ? layout : 'us',
      host_slots: config.host_slots || 0,
      // The slots the switcher offers, 0-based, from the count or list above.
      host_list: hostSlotList(config.host_slots || 0),
      host_names: config.host_names || [],
      active_host_entity: config.active_host_entity || null,
      caps_lock_entity: config.caps_lock_entity || null,
      show_mac: config.show_mac !== false,
      // Dropping a host's pairing is not something to do by accident, so the
      // button is off until it is asked for, and takes two taps once it is there.
      show_forget_host: config.show_forget_host === true,
      host_url: config.host_url || null,
      zoom: this._parseZoom(config.zoom),
    };
    // The switcher starts on the chain's first host. With no hosts of this
    // keyboard's own that is a linked keyboard's, which is what lets a card
    // drive one without a switcher to select it.
    const first = this._hostChain()[0];
    this._target = first ? { peer: first.peer, slot: first.slot, entry: first.entry, name: first.name } : null;
    this._activeSlot = first ? first.slot : 0;
    // Read by the .zoom wrapper. Set on the host so it applies whether or not
    // the card has rendered yet — custom properties inherit into shadow DOM.
    this.style.setProperty('--kb-zoom', this._config.zoom);
  }

  // Anything unparseable falls back to 1 rather than collapsing the card.
  _parseZoom(value) {
    const z = parseFloat(value);
    return Number.isFinite(z) ? Math.min(Math.max(z, 0.25), 3) : 1;
  }

  _initialize() {
    if (this._initialized) return;
    this._initialized = true;

    this._shift = false;
    this._capsLock = false;
    this._ctrl = false;
    this._alt = false;
    this._win = false;
    this._rshift = false;
    this._altgr = false;

    const shadow = this.attachShadow({ mode: 'open' });

    const style = document.createElement('style');
    style.textContent = `
      :host {
        display: block;
        height: 100%;
      }
      /* Drawn inside the remote card, under the remote its keyboard key belongs
         to: the keys alone, on that card's background, with no card or header of
         their own. The header stays in the DOM, so Caps Lock still follows the
         host. */
      :host([embedded]) {
        height: auto;
      }
      :host([embedded]) .card {
        background: none;
        box-shadow: none;
        border-radius: 0;
        padding: 0;
        height: auto;
        overflow: visible;
      }
      :host([embedded]) .header {
        display: none;
      }
      /* Where the remote card has no room to make them square, it makes them
         shorter instead (--kb-key-h, set on this element). */
      :host([embedded]) .key {
        min-height: var(--kb-key-h, 34px);
        font-size: var(--kb-key-fs, 13px);
      }
      /* The remote's keyboard key's Text size, when it has one (--kb-key-fs). */
      :host([embedded]) .key-space, :host([embedded]) .key-fkey {
        font-size: var(--kb-key-fs, 11px);
      }
      .card {
        background: var(--ha-card-background, var(--card-background-color, #fff));
        border-radius: var(--ha-card-border-radius, 12px);
        box-shadow: var(--ha-card-box-shadow, 0 2px 6px rgba(0,0,0,.15));
        padding: 12px;
        color: var(--primary-text-color);
        user-select: none;
        -webkit-user-select: none;
        box-sizing: border-box;
        height: 100%;
        display: flex;
        flex-direction: column;
        /* The key rows stretch to fill a taller card, but the keys have a
           minimum height — squeeze the card below that, or zoom in past what
           the width can hold, and this scrolls rather than letting the keyboard
           spill over its neighbours. */
        overflow: auto;
      }
      /* zoom rather than a transform, because it affects layout: the card's
         natural height tracks the zoom, so auto height still fits exactly.
         Stretching as a flex item is what keeps the key rows filling a taller
         card at any zoom. */
      .zoom {
        zoom: var(--kb-zoom, 1);
        display: flex;
        flex-direction: column;
        flex: 0 0 auto;
        /* Inside a zoomed element, 100% is the card's width divided by the
           zoom, so a flex:1 key would come out the same size on screen at every
           zoom — only the font would change. Multiplying back by the zoom pins
           the layout to the card's unzoomed width, so every length scales by
           exactly the zoom factor in both directions. It has to be an exact
           width rather than a min-width: a floor does nothing below zoom 1,
           which
           left small zooms full-width with shrunken text. Auto margins centre
           the result, and collapse to zero when it overflows, so nothing is
           pushed out of scroll range. */
        width: calc(100% * var(--kb-zoom, 1));
        /* Floor the block at the width its contents actually need, so every part
           of the card shares one width and the whole thing scrolls together.
           Without it the header (which cannot shrink) sets the scroll range while
           the key rows track the narrower visible width, so scrolling revealed a
           squashed keyboard instead of a full-size one. This is a content floor,
           not zoom scaling: the width above still does the zoom pinning, and
           min-content is measured inside the zoomed box so it scales too.
           Shrinking the card to fit a small slot is what the zoom option is for. */
        min-width: min-content;
        margin-inline: auto;
      }
      .header {
        font-size: 16px;
        font-weight: 500;
        margin-bottom: 8px;
        display: flex;
        align-items: center;
        gap: 8px;
        flex: 0 0 auto;
        /* Title, version, CAPS and the switcher on one line while they fit. The
           switcher drops to a line of its own rather than off the card when they
           do not -- a long host name or the Forget button can take it past a
           narrow column, and nothing here shrinks. */
        flex-wrap: wrap;
        row-gap: 4px;
      }
      .paste-bar {
        display: ${this._config.show_paste ? 'flex' : 'none'};
        align-items: center;
        gap: 4px;
        flex: 0 0 auto;
        margin-bottom: 8px;
      }
      .paste-bar textarea {
        flex: 1;
        min-width: 0;
        resize: none;
        /* Tall enough for the text line plus the horizontal scrollbar long
           text brings in - at 26px that scrollbar ate the line's bottom. */
        height: 40px;
        box-sizing: border-box;
        padding: 4px 8px;
        border: 1px solid var(--divider-color, #e0e0e0);
        border-radius: 6px;
        background: var(--secondary-background-color, #f0f0f0);
        color: var(--primary-text-color);
        font-size: 12px;
        font-family: inherit;
        font-weight: 400;
        line-height: 1.4;
        white-space: pre;
        overflow-x: auto;
        overflow-y: hidden;
        scrollbar-width: thin;
      }
      /* Typed live, a piece or key that did not go flashes the box. */
      .paste-bar textarea.tw-bad { border-color: var(--error-color, #db4437); }
      .paste-bar textarea::-webkit-scrollbar {
        height: 8px;
      }
      .paste-bar textarea::-webkit-scrollbar-thumb {
        background: var(--divider-color, #e0e0e0);
        border-radius: 4px;
      }
      .paste-bar textarea:focus {
        outline: none;
        border-color: var(--primary-color, #03a9f4);
      }
      .paste-auto {
        display: flex;
        align-items: center;
        gap: 3px;
        font-size: 11px;
        font-weight: 400;
        color: var(--secondary-text-color, #727272);
        cursor: pointer;
        user-select: none;
        white-space: nowrap;
      }
      .paste-auto input {
        margin: 0;
        accent-color: var(--primary-color, #03a9f4);
        cursor: pointer;
      }
      .paste-btn {
        height: 26px;
        padding: 0 10px;
        border: 1px solid var(--divider-color, #e0e0e0);
        border-radius: 6px;
        background: var(--secondary-background-color, #f0f0f0);
        color: var(--primary-text-color);
        font-size: 12px;
        font-family: inherit;
        cursor: pointer;
        white-space: nowrap;
        touch-action: manipulation;
      }
      .paste-btn:active {
        background: var(--primary-color, #03a9f4);
        color: #fff;
        border-color: var(--primary-color, #03a9f4);
      }
      .paste-btn:disabled {
        opacity: 0.55;
        cursor: default;
      }
      /* Small and muted: it answers "which build am I looking at" at a glance
         without competing with the card's name. */
      .caps-tag {
        font-size: 10px;
        font-weight: 700;
        letter-spacing: 0.5px;
        padding: 1px 5px;
        border: 1px solid var(--primary-color, #03a9f4);
        border-radius: 4px;
        color: var(--primary-color, #03a9f4);
      }
      .caps-tag[hidden] {
        display: none;
      }
      .header-ver {
        font-size: 11px;
        font-weight: 400;
        opacity: 0.55;
        letter-spacing: 0.3px;
        white-space: nowrap;
      }
      .header svg {
        width: 20px;
        height: 20px;
        fill: var(--primary-text-color);
        opacity: 0.7;
      }
      .kb-row {
        display: flex;
        gap: 3px;
        margin-bottom: 3px;
        /* Deliberately not stretching to fill a taller card: that grew the keys
           vertically without growing them sideways, so the zoom no longer kept
           its proportions. Height comes from the keys, scaled by the zoom. */
        flex: 0 0 auto;
      }
      .kb-row:last-child {
        margin-bottom: 0;
      }
      .key {
        flex: 1;
        /* A key must not be squeezed below its own label, or wide ones clip to
           "Shift R" -> "Shift" and the row stops contributing a real minimum for
           the block width above. This has to be spelled out: the automatic
           minimum a flex item would otherwise get is forced to zero by the
           overflow: hidden below, so leaving min-width off achieves nothing. */
        min-width: min-content;
        padding: 0 2px;
        min-height: 34px;
        box-sizing: border-box;
        border: 1px solid var(--divider-color, #e0e0e0);
        border-radius: 6px;
        background: var(--secondary-background-color, #f0f0f0);
        color: var(--primary-text-color);
        font-size: 13px;
        font-weight: 500;
        cursor: pointer;
        text-align: center;
        touch-action: manipulation;
        transition: background 0.08s, border-color 0.08s;
        line-height: 1.2;
        overflow: hidden;
        white-space: nowrap;
        outline: none;
        -webkit-tap-highlight-color: transparent;
        position: relative;
      }
      .key[data-altgr-label]::after {
        content: attr(data-altgr-label);
        position: absolute;
        bottom: 1px;
        right: 4px;
        font-size: 10px;
        opacity: 0.55;
        pointer-events: none;
      }
      .key:focus, .key:focus-visible { outline: none; }
      .key:active, .key.pressed {
        background: var(--primary-color, #03a9f4);
        color: #fff;
        border-color: var(--primary-color, #03a9f4);
      }
      .key.active {
        background: var(--primary-color, #03a9f4);
        color: #fff;
        border-color: var(--primary-color, #03a9f4);
      }
      .key.caps-active {
        background: var(--warning-color, #ff9800);
        color: #fff;
        border-color: var(--warning-color, #ff9800);
      }
      .key-fkey {
        font-size: 11px;
        padding: 0 2px;
        min-height: 26px;
      }
      .key.kb-l-top {
        border-bottom-left-radius: 0;
        border-bottom-right-radius: 0;
        border-bottom-color: transparent;
        position: relative;
        z-index: 1;
        overflow: visible;
      }
      .key.kb-l-top::after {
        content: '';
        position: absolute;
        top: 100%;
        left: -1px;
        right: -1px;
        height: 5px;
        background: var(--secondary-background-color, #f0f0f0);
        border-left: 1px solid var(--divider-color, #e0e0e0);
        border-right: 1px solid var(--divider-color, #e0e0e0);
        pointer-events: none;
      }
      .key.kb-l-top:active::after, .key.kb-l-top.pressed::after {
        background: var(--primary-color, #03a9f4);
        border-color: var(--primary-color, #03a9f4);
      }
      .key.kb-l-bot {
        border-top-left-radius: 0;
      }
      .key-space {
        font-size: 11px;
        letter-spacing: 2px;
      }
      .fkey-row {
        display: ${this._config.show_fkeys ? 'flex' : 'none'};
      }
      .header-right {
        margin-left: auto;
        display: flex;
        align-items: center;
        gap: 6px;
      }
      .host-btn {
        width: 24px;
        height: 24px;
        border: 1px solid var(--divider-color, #e0e0e0);
        border-radius: 4px;
        background: var(--secondary-background-color, #f0f0f0);
        color: var(--primary-text-color);
        font-size: 12px;
        font-weight: 700;
        cursor: pointer;
        display: flex;
        align-items: center;
        justify-content: center;
        touch-action: manipulation;
        padding: 0;
      }
      .host-btn:active {
        background: var(--primary-color, #03a9f4);
        color: #fff;
      }
      /* Fixed at the width of its armed label, as on the device page, so the
         swap to Confirm? cannot slide the arrows out from under a finger. */
      .host-forget {
        width: 62px;
        margin-left: 6px;
        font-size: 11px;
        font-weight: 600;
        color: #c44;
      }
      .host-forget.armed,
      .host-forget:not(.off):active {
        background: #c44;
        border-color: #c44;
        color: #fff;
      }
      /* The device publishes no forget_host action: the button says so in its
         tooltip rather than arming, so it must not look or press as if it
         could. */
      .host-forget.off,
      .host-forget.off:active {
        opacity: .45;
        background: var(--secondary-background-color, #f0f0f0);
        border-color: var(--divider-color, #e0e0e0);
        color: var(--secondary-text-color, #888);
        cursor: default;
      }
      .host-info {
        text-align: center;
        /* Fixed, not min-width:0: the arrows must not move as the name changes
           length, or stepping through hosts walks the button out from under
           your finger. A longer name ellipses instead of pushing them. */
        width: 84px;
        flex: 0 0 84px;
      }
      .host-name {
        font-size: 12px;
        font-weight: 600;
        color: var(--primary-text-color);
        line-height: 1.2;
      white-space: nowrap;
      overflow: hidden;
      text-overflow: ellipsis;
      }
      .host-addr {
        font-size: 12px;
        font-weight: 400;
        color: var(--secondary-text-color, #888);
        font-family: monospace;
        white-space: nowrap;
      /* 17ch is exactly a MAC in this monospace font, so the field keeps its
         width whether it shows an address or "Empty". */
      width: 17ch;
      text-align: right;
      overflow: hidden;
      }
    `;

    const card = document.createElement('div');
    card.className = 'card';

    // Everything sits inside the zoom wrapper; the card itself must stay
    // unzoomed so its height keeps matching the slot the section gives it.
    const zoom = document.createElement('div');
    zoom.className = 'zoom';
    card.appendChild(zoom);

    // Header
    const header = document.createElement('div');
    header.className = 'header';
    const defaultName = 'BLE Keyboard';
    header.innerHTML = `
      <svg viewBox="0 0 24 24"><path d="M19 10h-2V8h2v2zm0 4h-2v-2h2v2zm-4-4h-2V8h2v2zm0 4h-2v-2h2v2zm0 4H9v-2h6v2zm-8-8H5V8h2v2zm0 4H5v-2h2v2zM20 5H4c-1.1 0-2 .9-2 2v10c0 1.1.9 2 2 2h16c1.1 0 2-.9 2-2V7c0-1.1-.9-2-2-2z"/></svg>
      <span class="header-name">${this._config.name || defaultName}</span>
      <span class="header-ver" title="Card version — from the ?v= its importer used">${CARD_VER === 'unversioned' ? CARD_VER : 'v' + CARD_VER}</span>
      <span class="caps-tag" title="Caps Lock is on at the host" hidden>CAPS</span>
    `;
    this._capsTag = header.querySelector('.caps-tag');
    // Host switcher in header
    if (this._hostChain().length > 1) {
      this._hostSlots = [];

      const hostRight = document.createElement('div');
      hostRight.className = 'header-right';

      const prevBtn = document.createElement('button');
      prevBtn.className = 'host-btn';
      prevBtn.textContent = '\u25C0';
      prevBtn.addEventListener('pointerdown', (e) => {
        e.preventDefault();
        this._stepHost(-1);
      });

      const nextBtn = document.createElement('button');
      nextBtn.className = 'host-btn';
      nextBtn.textContent = '\u25B6';
      nextBtn.addEventListener('pointerdown', (e) => {
        e.preventDefault();
        this._stepHost(1);
      });

      const hostInfo = document.createElement('div');
      hostInfo.className = 'host-info';
      this._hostInfoEl = hostInfo;
      this._hostNameEl = document.createElement('div');
      this._hostNameEl.className = 'host-name';
      hostInfo.appendChild(this._hostNameEl);
      // Tapping the name moves a whole keyboard along, for when there are
      // more hosts than anyone wants to step through.
      if (this._config.peer_hosts.length) {
        this._hostNameEl.style.cursor = 'pointer';
        this._hostNameEl.title = 'Tap to switch keyboard';
        this._hostNameEl.addEventListener('pointerdown', (e) => {
          e.preventDefault();
          this._stepHost(1, true);
        });
      }

      // MAC sits to the left of the selector, outside .host-info, so the name
      // stays vertically centred between the arrows whether or not it's shown.
      this._hostAddrEl = document.createElement('span');
      this._hostAddrEl.className = 'host-addr';

      hostRight.appendChild(this._hostAddrEl);
      hostRight.appendChild(prevBtn);
      hostRight.appendChild(hostInfo);
      hostRight.appendChild(nextBtn);

      // Forget host: two taps, as on the device page. A brush against it only
      // arms, and the armed tap belongs to the host that was showing — stepping
      // away disarms it, in _updateHostDisplay.
      if (this._config.show_forget_host) {
        const forgetBtn = document.createElement('button');
        forgetBtn.className = 'host-btn host-forget';
        forgetBtn.id = 'host-forget';
        forgetBtn.textContent = 'Forget';
        forgetBtn.title = 'Remove the Bluetooth pairing for the host shown and clear its stored address.\n'
          + 'Disconnects it if it is the active host.\n\nTap once to arm, tap again to confirm.';
        this._forgetTitle = forgetBtn.title;
        forgetBtn.addEventListener('click', () => {
          if (this._forgetOff) return;   // nothing to call; the tooltip says why
          if (!this._forgetArm) {
            this._forgetArm = this._shownHost();
            forgetBtn.textContent = 'Confirm?';
            forgetBtn.classList.add('armed');
            this._forgetTimer = setTimeout(() => this._disarmForget(), 3000);
          } else {
            this._disarmForget();
            this._forgetHost();
          }
        });
        this._forgetEl = forgetBtn;
        hostRight.appendChild(forgetBtn);
      }
      header.appendChild(hostRight);

      this._startHostPolling();
    }

    zoom.appendChild(header);

    // Paste bar — its own line between the header and the keys; hidden via
    // CSS when show_paste is off (same pattern as the F-key row).
    zoom.appendChild(this._buildPasteBar());
    // One device-registry lookup serves two purposes: the friendly name (when no
    // title was configured) and the ESP's own URL, which HA fills in as
    // configuration_url because web_control requires the web_server component.
    const wantsName = !this._config.name;
    const wantsUrl = this._config.host_list.length > 1 && !this._config.host_url;
    if ((wantsName || wantsUrl) && this._hass) {
      const nameSpan = header.querySelector('.header-name');
      const slug = this._config.device.replace(/-/g, '_');
      this._hass.callWS({ type: 'config/device_registry/list' }).then(devices => {
        const dev = devices.find(d => d.name_by_user
          ? d.name_by_user.replace(/[^a-z0-9]/gi, '_').toLowerCase() === slug
          : (d.name || '').replace(/[^a-z0-9]/gi, '_').toLowerCase() === slug);
        if (!dev) return;
        if (wantsName) nameSpan.textContent = dev.name_by_user || dev.name;
        if (wantsUrl && dev.configuration_url) {
          this._deviceUrl = dev.configuration_url;
          this._pollHosts();   // the first poll ran before the URL was known
        }
      }).catch(() => { /* keep default */ });
    }

    // Store key elements for label updates
    this._charKeys = [];
    this._modifierBtns = { shift: [], ctrl: [], alt: [], win: [], rshift: [], altgr: [] };

    // Build keyboard rows
    const rows = (LAYOUTS[this._config.layout] || LAYOUTS.us).ROWS;
    rows.forEach((row, rowIdx) => {
      const rowDiv = document.createElement('div');
      rowDiv.className = rowIdx === 0 ? 'kb-row fkey-row' : 'kb-row';

      row.forEach((keyDef, keyIdx) => {
        const btn = document.createElement('button');
        btn.className = 'key';
        if (rowIdx === 0) btn.classList.add('key-fkey');
        if (keyDef.char === ' ') btn.classList.add('key-space');
        if (keyDef.cls) btn.classList.add(keyDef.cls);
        if (keyDef.flex) btn.style.flex = keyDef.flex;

        btn.textContent = keyDef.char === ' ' ? 'Space' : keyDef.label;
        btn.dataset.row = rowIdx;
        btn.dataset.key = keyIdx;
        if (keyDef.altgrLabel) btn.dataset.altgrLabel = keyDef.altgrLabel;

        // Track char keys for label updates
        if (keyDef.type === 'char' && keyDef.shiftLabel) {
          this._charKeys.push({ btn, keyDef });
        }

        // Track modifier buttons
        if (keyDef.type === 'modifier' && this._modifierBtns[keyDef.mod]) {
          this._modifierBtns[keyDef.mod].push(btn);
        }

        // Track caps button
        if (keyDef.type === 'caps') {
          this._capsBtn = btn;
        }

        rowDiv.appendChild(btn);
      });

      zoom.appendChild(rowDiv);
    });

    shadow.appendChild(style);
    shadow.appendChild(card);

    // Visual press feedback — L-Enter halves stay in sync so the full L
    // (top + bridge + bottom) highlights as one when either half is pressed.
    const setPressed = (btn, on) => {
      if (!btn) return;
      btn.classList.toggle('pressed', on);
      let partner = null;
      if (btn.classList.contains('kb-l-top')) partner = shadow.querySelector('.key.kb-l-bot');
      else if (btn.classList.contains('kb-l-bot')) partner = shadow.querySelector('.key.kb-l-top');
      if (partner) partner.classList.toggle('pressed', on);
    };
    const keyDefOf = (btn) => {
      const rows = (LAYOUTS[this._config.layout] || LAYOUTS.us).ROWS;
      return rows[parseInt(btn.dataset.row)][parseInt(btn.dataset.key)];
    };

    // Delegated event handler. The key fires on pointerUP, not down: a press
    // long enough to be a hold puts the key down on the host instead, and if the
    // tap had already gone on the way down the character would arrive twice.
    // pid is the finger pressing downBtn: a lift, a slip or a cancel from any
    // other is not this press's.
    let downBtn = null, sx = 0, sy = 0, live = false, pid = null;
    card.addEventListener('pointerdown', (e) => {
      const btn = e.target.closest('.key');
      if (!btn) return;
      e.preventDefault();
      // Another finger landing before the last one lifts, as two thumbs type: the
      // key still waiting for its lift is sent now, or it was never typed at all.
      if (downBtn && e.pointerId !== pid) {
        const waiting = live && !this._heldBtn && !this._holdArmed;
        setPressed(downBtn, false);
        if (waiting) this._onKeyPress(keyDefOf(downBtn));
      }
      pid = e.pointerId;
      // Lift whatever was still down first. One key's worth of state is kept
      // here, so a second finger would otherwise overwrite the reference to the
      // key already held and leave it down on the host with nothing to release
      // it — two thumbs on a phone is an ordinary way to use this.
      this._endKeyHold();
      this._holdArmed = false;
      downBtn = btn; sx = e.clientX; sy = e.clientY; live = true;
      setPressed(btn, true);
      // Capture, so a pointer released away from the key still reports here.
      // Without it a release outside the button never fires pointerup on it, and
      // with a key held that is one left down on the host rather than a lost tap.
      try { btn.setPointerCapture(e.pointerId); } catch (_) { /* not fatal */ }

      const keyDef = keyDefOf(btn);
      // Characters and special keys can be held. Not modifiers or Caps Lock:
      // those are sticky toggles here, and a real keyboard repeats neither.
      if (keyDef.type !== 'char' && keyDef.type !== 'special') return;
      // Longer for a finger than for a mouse. A click is over in well under a
      // fifth of a second; a deliberate tap with a thumb runs to a third or a
      // half of one, so a single threshold low enough to feel responsive under a
      // mouse turns ordinary taps on a phone into holds.
      const wait = e.pointerType === 'touch' ? 450 : 200;
      this._holdTimer = setTimeout(() => {
        this._holdTimer = null;
        if (live) this._startKeyHold(keyDef, btn, setPressed);
      }, wait);
    });
    card.addEventListener('pointermove', (e) => {
      if (!live || e.pointerId !== pid) return;
      if (Math.abs(e.clientX - sx) + Math.abs(e.clientY - sy) <= 10) return;
      // Past the slop. Before the key is down that is a slip or the start of a
      // scroll and cancels the press. Once it IS down it means nothing: the
      // pointer is captured, so the release arrives wherever it happens, and a
      // mouse that shifts a few pixels while a key is held is not someone
      // changing their mind — cancelling there stops a long press part-way.
      if (this._heldBtn) return;
      live = false; setPressed(downBtn, false);
      clearTimeout(this._holdTimer); this._holdTimer = null;
    });
    const endPress = (e) => {
      if (e.pointerId !== pid) return;
      clearTimeout(this._holdTimer); this._holdTimer = null;
      if (this._heldBtn) {
        // It typed once on the way down and has been repeating since, so the
        // release is the whole keystroke — tapping as well would type twice.
        this._endKeyHold();
      } else if (live && downBtn && !this._holdArmed) {
        // Not once a hold was asked for: it typed the key, even if it never
        // landed or was let go early, as when the window loses focus.
        this._onKeyPress(keyDefOf(downBtn));
      }
      setPressed(downBtn, false);
      live = false; downBtn = null; pid = null;
    };
    card.addEventListener('pointerup', endPress);
    // The browser took the touch for something else, a scroll or a gesture of its
    // own: a key held is let go, and one not yet sent is not typed.
    card.addEventListener('pointercancel', (e) => { if (e.pointerId === pid) live = false; endPress(e); });
    // Fires after pointerup, so the guard is what stops a double release; it is
    // here for capture being taken away without one.
    card.addEventListener('lostpointercapture', (e) => { if (this._heldBtn) endPress(e); });
  }

  // ── Press and hold ──
  // The key is left DOWN on the host, which then repeats it at whatever rate its
  // own keyboard settings say. That is what a real keyboard does, and why there
  // is no repeat timer here: one driven from the card would send a service call
  // per repeated character at a rate matching nobody's machine.
  _startKeyHold(keyDef, btn, setPressed) {
    const req = this._keyRequest(keyDef);
    if (!req) return;
    this._heldBtn = btn;
    this._holdArmed = true;
    // Chained so a release can never overtake the hold it belongs to.
    this._opChain = (this._opChain || Promise.resolve()).catch(() => {})
      .then(() => this._runAction(req.hold))
      .catch(() => {
        // Never landed. A lost keystroke is worse than a missing repeat, and the
        // key may or may not have gone down — so lift, then type it once.
        if (this._heldBtn !== btn) return;
        this._heldBtn = null;
        setPressed(btn, false);
        this._runAction('release');
        req.tap();
        this._clearStickyMods();
      });
    // Every other release waits on an event. This one does not: a key still down
    // because a pointerup never arrived types forever.
    clearTimeout(this._holdWatch);
    this._holdWatch = setTimeout(() => this._endKeyHold(), 15000);
  }

  _endKeyHold() {
    clearTimeout(this._holdTimer); this._holdTimer = null;
    if (!this._heldBtn) return;
    this._heldBtn.classList.remove('pressed');
    this._heldBtn = null;
    clearTimeout(this._holdWatch); this._holdWatch = null;
    this._opChain = (this._opChain || Promise.resolve()).catch(() => {})
      .then(() => this._runAction('release'))
      // Retried once: a release that never lands leaves the key down on the
      // host, and the device then swallows both a re-hold and a tap of that key.
      .catch(() => this._runAction('release'));
    this._clearStickyMods();
  }

  _sendString(text) {
    if (!this._hass) return;
    // A linked keyboard is typed on through its action verb. The device takes
    // that one verbatim to the end of the string, so text carrying a '|' — a
    // character this card can type — arrives whole.
    //
    // It crosses to that keyboard as a form-encoded request body, which has a
    // budget of about a kilobyte, so long text goes in pieces measured the way
    // that body encodes them. 35 ms apart: the far side drops an identical
    // string repeated inside 30 ms, which repetitive text would trigger.
    if (this._peerName()) {
      const cost = (ch) => (ch === ' ' || /^[A-Za-z0-9*\-._]$/.test(ch)) ? 1 : 3 * new TextEncoder().encode(ch).length;
      const parts = [];
      let cur = '', len = 0;
      for (const ch of text) {
        const n = cost(ch);
        if (len + n > 400 && cur) { parts.push(cur); cur = ''; len = 0; }
        cur += ch;
        len += n;
      }
      if (cur) parts.push(cur);
      return parts.reduce((chain, part) => chain
        .then(() => this._runAction('string:' + part))
        .then(() => new Promise(r => setTimeout(r, 35))), Promise.resolve());
    }
    // Returned so the paste bar can react to success/failure; key taps ignore it.
    return this._hass.callService('esphome', this._svc('send_string'), { keys: text });
  }

  _buildPasteBar() {
    const bar = document.createElement('div');
    bar.className = 'paste-bar';

    const ta = document.createElement('textarea');
    ta.rows = 1;
    ta.maxLength = 5000;
    ta.placeholder = 'Type or paste';
    ta.setAttribute('autocapitalize', 'off');
    ta.spellcheck = false;

    const clipBtn = document.createElement('button');
    clipBtn.className = 'paste-btn';
    clipBtn.textContent = '📋';
    clipBtn.title = 'Read clipboard & type it';
    clipBtn.style.display = 'none';

    const autoLabel = document.createElement('label');
    autoLabel.className = 'paste-auto';
    autoLabel.title = 'Ticked, it goes as you type: Enter, Tab and the arrows go to the host as keys, as in the ' +
      'remote card\'s typing box, and a paste is typed at once. Untick to write first and send it whole with Send or Enter.';
    const autoCk = document.createElement('input');
    autoCk.type = 'checkbox';
    autoLabel.appendChild(autoCk);
    autoLabel.appendChild(document.createTextNode('auto'));

    const sendBtn = document.createElement('button');
    sendBtn.className = 'paste-btn';
    sendBtn.textContent = 'Send';

    const send = (text, fromField) => {
      // CRLF and bare CR both become LF - the firmware maps BOTH to Enter, so
      // Windows clipboard text would double-Enter without this. Unlike the
      // device web page there is no chunking: the ESPHome native API carries
      // the whole string in one service call.
      text = text.replace(/\r\n/g, '\n').replace(/\r/g, '\n');
      if (!text) return;
      if (text.length > 5000) {
        if (!confirm('Text is ' + text.length + ' characters; only the first 5000 will be typed. Continue?')) return;
        text = text.slice(0, 5000);
      }
      sendBtn.disabled = true;
      clipBtn.disabled = true;
      Promise.resolve(this._sendString(text)).then(() => {
        if (fromField) ta.value = '';
      }).catch((e) => {
        alert('Send failed - ' + (e && e.message ? e.message : e));
      }).finally(() => {
        sendBtn.disabled = false;
        clipBtn.disabled = false;
      });
    };

    // Ticked, the box is a typing box like the remote card's: what is typed goes
    // as it is typed, and Enter, Tab, the arrows and the rest go to the host as
    // keys. Unticked it is written in first and goes whole with Send or Enter. The
    // ticks are kept in this browser, unticked until one is made.
    const offline = () => !this._hass;
    typeWire(ta, {
      text: (s) => (offline() ? Promise.reject(new Error('not connected')) : Promise.resolve(this._sendString(s))),
      key: (m, k) => (offline() ? Promise.reject(new Error('not connected')) : Promise.resolve(this._sendKey(m, k))),
    }, { auto: autoCk, store: 'blekb_card_paste_auto', def: false, liveOnly: true });
    // Typed live, there is nothing left in the box for Send to send.
    const showSend = () => { sendBtn.style.display = autoCk.checked ? 'none' : ''; };
    showSend();
    autoCk.addEventListener('change', showSend);

    sendBtn.addEventListener('click', () => send(ta.value, true));
    // Written first, Enter sends; Shift+Enter inserts a newline. Ticked, Enter
    // is the host's own, sent by the typing box.
    ta.addEventListener('keydown', (e) => {
      if (autoCk.checked || e.isComposing) return;
      if (e.key === 'Enter' && !e.shiftKey) {
        e.preventDefault();
        send(ta.value, true);
      }
    });
    // Ticked: grab a paste straight from the paste event (works on plain HTTP
    // origins where navigator.clipboard does not exist) and type it whole.
    ta.addEventListener('paste', (e) => {
      if (!autoCk.checked) return;
      const t = (e.clipboardData || window.clipboardData).getData('text');
      if (t) {
        e.preventDefault();
        send(t, false);
      }
    });
    // One-tap clipboard read - the API only exists on secure origins, so the
    // button stays hidden when HA is reached over plain HTTP.
    if (navigator.clipboard && navigator.clipboard.readText) {
      clipBtn.style.display = '';
      clipBtn.addEventListener('click', () => {
        navigator.clipboard.readText().then((t) => { if (t) send(t, false); }).catch(() => ta.focus());
      });
    }

    bar.appendChild(ta);
    bar.appendChild(clipBtn);
    bar.appendChild(autoLabel);
    bar.appendChild(sendBtn);
    return bar;
  }

  // Returned so the typing box can tell a key that went from one that didn't;
  // the keys ignore it.
  _sendKey(modifier, keycode) {
    if (!this._hass) return undefined;
    if (this._peerName()) return this._runAction(`combo:${modifier}:${keycode}`);
    return this._hass.callService('esphome', this._svc('send_key'), { modifier, keycode });
  }

  // Run an action string on the device. The one route that reaches it from a
  // dashboard on https, where a direct fetch to the device would be blocked.
  _runAction(action) {
    if (!this._hass) return Promise.resolve();
    return this._hass.callService('esphome', this._svc('run_action'),
      { action: this._peerName() ? `peer:${this._peerName()}:${action}` : action });
  }

  // What a key sends, as the call that taps it and the action string that holds
  // the same thing down. Both come from one piece of arithmetic so a held key
  // and a tapped one can never disagree about which character or keycode they
  // meant. Null for the keys that send nothing on their own.
  _keyRequest(keyDef) {
    let modBits = 0;
    if (this._ctrl) modBits |= 0x01;
    if (this._alt) modBits |= 0x04;
    if (this._win) modBits |= 0x08;
    if (this._altgr) modBits |= 0x40;
    if (this._rshift) modBits |= 0x20;

    if (keyDef.type === 'char') {
      if (modBits !== 0) {
        // Modifier combo — send as keycode
        if (this._shift) modBits |= 0x02;
        const code = keyDef.keycode;
        return { tap: () => this._sendKey(modBits, code), hold: `key_hold:${modBits}:${code}` };
      }
      // Pure typing — use send_string, because which physical key types a
      // character depends on the layout and only the device knows that. Held,
      // the device resolves it the same way: hold:string:<char>.
      const anyShift = this._shift || this._rshift;
      const shifted = capsKey(keyDef) ? (anyShift !== this._capsLock) : anyShift;   // XOR for letters
      const ch = shifted ? keyDef.shiftChar : keyDef.char;
      return { tap: () => this._sendString(ch), hold: `hold:string:${ch}` };
    }

    if (keyDef.type === 'special') {
      if (this._shift) modBits |= 0x02;
      return {
        tap: () => this._sendKey(modBits, keyDef.keycode),
        hold: `key_hold:${modBits}:${keyDef.keycode}`,
      };
    }
    return null;   // modifier and caps are handled by _onKeyPress, and never hold
  }

  // One key consumes the sticky modifiers, whether it was tapped or held.
  _clearStickyMods() {
    if (this._shift) this._toggleModifier('shift');
    if (this._rshift) this._toggleModifier('rshift');
    if (this._ctrl) this._toggleModifier('ctrl');
    if (this._alt) this._toggleModifier('alt');
    if (this._win) this._toggleModifier('win');
    if (this._altgr) this._toggleModifier('altgr');
  }

  _onKeyPress(keyDef) {
    if (keyDef.type === 'modifier') {
      this._toggleModifier(keyDef.mod);
      return;
    }

    if (keyDef.type === 'caps') {
      this._capsLock = !this._capsLock;
      this._capsTapAt = Date.now();
      if (this._capsBtn) {
        this._capsBtn.classList.toggle('caps-active', this._capsLock);
      }
      this._sendKey(0x00, 0x39);
      this._updateKeyLabels();
      return;
    }

    const req = this._keyRequest(keyDef);
    if (req) req.tap();
    this._clearStickyMods();
  }

  _toggleModifier(mod) {
    this[`_${mod}`] = !this[`_${mod}`];
    const active = this[`_${mod}`];

    if (this._modifierBtns[mod]) {
      this._modifierBtns[mod].forEach(btn => btn.classList.toggle('active', active));
    }

    if (mod === 'shift' || mod === 'rshift') {
      this._updateKeyLabels();
    }
  }

  _updateKeyLabels() {
    const sh = (this._shift || this._rshift) !== this._capsLock;
    this._charKeys.forEach(({ btn, keyDef }) => {
      if (capsKey(keyDef)) {
        btn.textContent = sh ? keyDef.shiftLabel : keyDef.label;
      } else {
        btn.textContent = (this._shift || this._rshift) ? keyDef.shiftLabel : keyDef.label;
      }
    });
  }


  // The switcher's hosts, in order: this keyboard's, then each linked
  // keyboard's. One entry per host, so stepping is just walking this list. Each
  // carries the name configured for it — names line up with the hosts shown, so
  // three names belong to the three hosts chosen rather than to slots 1 to 3.
  _hostChain() {
    const chain = [];
    const names = this._config.host_names || [];
    this._config.host_list.forEach((slot, i) => chain.push({ peer: null, slot, entry: null, name: names[i] }));
    for (const k of (this._config.peer_hosts || [])) {
      hostSlotList(k.slots || 0).forEach((slot, i) =>
        chain.push({ peer: k.peer || null, slot, entry: k, name: (k.names || [])[i] }));
    }
    return chain;
  }

  // The name configured for one of this keyboard's slots, if the switcher shows
  // it at all. Looked up by position for the same reason as above.
  _configNameFor(slot) {
    const i = this._config.host_list.indexOf(slot);
    return i < 0 ? undefined : (this._config.host_names || [])[i];
  }

  // Which keyboard this card drives: the one the selected host belongs to.
  _peerName() {
    // Embedded in the remote card, it types wherever that card's keys go, which
    // that card alone knows.
    if (this._peerSource) return this._peerSource();
    return (this._target && this._target.peer) || null;
  }

  // This keyboard's own host can change without the card: another card, the web
  // page, a physical button. The switcher has to step from where the keyboard
  // really is, so its position follows the active slot — otherwise the first
  // press after an outside switch only asks for the host it is already on, and
  // reads as a press that did nothing. A slot this card does not list leaves the
  // position alone: stepping carries on from the last host it showed.
  _syncTargetToActive() {
    if (this._peerName()) return;
    const c = this._hostChain().find(x => !x.peer && x.slot === this._activeSlot);
    if (c) this._target = { peer: null, slot: c.slot, entry: null, name: c.name };
  }

  _chainIndex(chain) {
    const t = this._target || { peer: null, slot: this._activeSlot || 0 };
    const i = chain.findIndex(c => c.peer === t.peer && c.slot === t.slot);
    return i < 0 ? 0 : i;
  }

  // One step along the chain, or — from a tap on the keyboard's name — to the
  // first host of the next keyboard along.
  _stepHost(delta, wholeKeyboard) {
    const chain = this._hostChain();
    if (chain.length < 2) return;
    let i = this._chainIndex(chain);
    if (wholeKeyboard) {
      const from = chain[i].peer, next = chain.findIndex((c, j) => j > i && c.peer !== from);
      i = next < 0 ? 0 : next;
    } else {
      i = (i + delta + chain.length) % chain.length;
    }
    const c = chain[i];
    this._target = { peer: c.peer, slot: c.slot, entry: c.entry, name: c.name };
    this._activeSlot = c.slot;
    this._switchHost(c.slot);
  }

  // A linked keyboard's host is named by its peer_hosts entry, and this
  // keyboard's /hosts says nothing about its address.
  _peerHostLabel() {
    const t = this._target;
    if (!t || !t.peer) return null;
    const label = (t.entry && (t.entry.label || t.entry.peer)) || t.peer;
    return `${label}: ${t.name || 'Host ' + (t.slot + 1)}`;
  }

  // Every name the switcher can show, so the field can be sized to the longest
  // of them rather than to a guess. A linked keyboard's hosts carry its name as
  // well as their own, which no 84px field was ever going to hold.
  _hostLabels() {
    return this._hostChain().map(c => {
      if (c.peer) {
        const label = (c.entry && (c.entry.label || c.entry.peer)) || c.peer;
        return `${label}: ${c.name || 'Host ' + (c.slot + 1)}`;
      }
      const api = this._hostSlots.find(s => s.slot === c.slot);
      return c.name || (api && api.name) || 'Host ' + (c.slot + 1);
    });
  }

  // Widen the name field to fit the longest of them, measured rather than
  // estimated: the element is the one that will draw it, so its own scrollWidth
  // is the answer whatever the theme's font. Sized once for the whole set, not
  // per host — the arrows must not move as the name changes, or stepping walks
  // the button out from under your finger. Capped so a silly name cannot eat
  // the header.
  _fitHostInfo() {
    if (!this._hostNameEl || !this._hostInfoEl) return;
    const labels = this._hostLabels();
    const key = labels.join('\u0001');
    if (key === this._hostFitKey) return;
    const keep = this._hostNameEl.textContent;
    let w = 0;
    for (const t of labels) {
      this._hostNameEl.textContent = t;
      w = Math.max(w, this._hostNameEl.scrollWidth);
    }
    this._hostNameEl.textContent = keep;
    if (!w) return;   // not laid out yet; measured again on the next repaint
    this._hostFitKey = key;
    const px = Math.min(Math.max(w + 4, 84), 200);
    this._hostInfoEl.style.width = `${px}px`;
    this._hostInfoEl.style.flexBasis = `${px}px`;
  }

  _switchHost(slot) {
    if (!this._hass) return;
    this._activeSlot = slot;
    // A linked keyboard switches its own host the same way its keys go there.
    if (this._peerName()) {
      this._runAction(`switch_host:${slot}`);
    } else {
      const slug = this._config.device.replace(/-/g, '_');
      this._hass.callService('esphome', `${slug}_switch_host`, { slot });
    }
    this._updateHostDisplay();
  }

  // The host the switcher is showing: a linked keyboard's comes from the
  // target, this keyboard's from the slot it is really on.
  _shownHost() {
    const t = this._target;
    return t && t.peer ? { peer: t.peer, slot: t.slot } : { peer: null, slot: this._activeSlot || 0 };
  }

  // The action name as the call sends it: Home Assistant registers an ESPHome
  // device's actions under its name with the dashes underscored.
  _svc(name) {
    return `${this._config.device.replace(/-/g, '_')}_${name}`;
  }

  // Why Forget cannot do anything, or null when it can. The device publishes
  // forget_host only with api_services: true, or a hand-written service of that
  // name, and a config grown from the per-card yaml snippets often has
  // switch_host without it — in which case the call comes back as an unknown
  // action in a toast, after the host has already been confirmed away.
  _forgetUnavailable() {
    // No registry at all (an early hass, or a harness): assume the call works
    // rather than grey out a button that would have.
    const reg = this._hass && this._hass.services;
    if (!reg) return null;
    // A linked keyboard's host is forgotten by that keyboard, through this
    // one's run_action, so that is the action which has to exist.
    const name = this._shownHost().peer ? 'run_action' : 'forget_host';
    if (reg.esphome && reg.esphome[this._svc(name)]) return null;
    return `This device publishes no ${name} action.\n`
      + `Set api_services: true on the component and flash it, or add a ${name} service to`
      + ` its api: section. A device Home Assistant has not connected to has no actions either.`;
  }

  _syncForget() {
    if (!this._forgetEl) return;
    const why = this._forgetUnavailable();
    if (why === this._forgetOff) return;
    this._forgetOff = why;
    if (why) this._disarmForget();
    this._forgetEl.classList.toggle('off', !!why);
    this._forgetEl.setAttribute('aria-disabled', why ? 'true' : 'false');
    // Not the disabled attribute: a disabled button takes no pointer events, so
    // the tooltip that explains all this would never show.
    this._forgetEl.title = why || this._forgetTitle;
  }

  _disarmForget() {
    clearTimeout(this._forgetTimer);
    this._forgetArm = null;
    if (!this._forgetEl) return;
    this._forgetEl.textContent = 'Forget';
    this._forgetEl.classList.remove('armed');
  }

  // Drops the pairing for the host shown — the service the device page's Forget
  // Host posts to, and for a linked keyboard's host, that keyboard's own.
  _forgetHost() {
    if (!this._hass) return;
    const h = this._shownHost();
    if (h.peer) {
      this._runAction(`forget_host:${h.slot}`);
    } else {
      this._hass.callService('esphome', this._svc('forget_host'), { slot: h.slot });
    }
    // That slot is empty now; read it back rather than wait out the 30s poll.
    setTimeout(() => this._pollHosts(), 1000);
  }

  // Slot metadata (MAC, ESP-side name, occupied) comes straight from the device.
  // /hosts returns every slot at once, so a host switch repaints from this cache
  // with no refetch — the poll only exists to notice new or forgotten bonds,
  // which is why it runs every 30s rather than continuously.
  _startHostPolling() {
    if (this._hostPollInterval) return;
    this._pollHosts();
    this._hostPollInterval = setInterval(() => this._pollHosts(), 30000);
  }

  connectedCallback() {
    if (this._initialized && this._config && this._config.host_list.length > 1) {
      this._startHostPolling();
    }
    // A key still down when the dashboard stops being looked at would type into
    // whatever the host does next, for as long as it takes someone to notice.
    // Free when nothing is held, so neither can disturb a remote card's
    // push-to-talk — release lifts everything the device holds.
    if (!this._releaseOnLeave) {
      this._releaseOnLeave = () => this._endKeyHold();
      this._releaseOnHide = () => { if (document.hidden) this._endKeyHold(); };
    }
    window.addEventListener('blur', this._releaseOnLeave);
    window.addEventListener('pagehide', this._releaseOnLeave);
    document.addEventListener('visibilitychange', this._releaseOnHide);
  }

  disconnectedCallback() {
    clearInterval(this._hostPollInterval);
    this._hostPollInterval = null;
    // Navigating away from the view mid-press is a release that would otherwise
    // never be sent — the card is gone before any pointer event arrives.
    this._endKeyHold();
    window.removeEventListener('blur', this._releaseOnLeave);
    window.removeEventListener('pagehide', this._releaseOnLeave);
    document.removeEventListener('visibilitychange', this._releaseOnHide);
  }

  // Resolves the ESP's base URL: an explicit host_url wins, otherwise the
  // configuration_url HA recorded for the device.
  _hostBaseUrl() {
    const url = this._config.host_url || this._deviceUrl;
    return url ? url.replace(/\/+$/, '').replace(/\/ble_keyboard$/, '') : '';
  }

  _pollHosts() {
    // /hosts answers for the keyboard this card points at; while a linked
    // keyboard's host is the one selected, its names come from peer_hosts and
    // this keyboard's answer would only fight the selection.
    if (!this._hass || !this._config.host_list.length || this._peerName()) return;
    const baseUrl = this._hostBaseUrl();
    if (!baseUrl) {
      this._updateHostDisplay();
      return;
    }
    // The endpoint sends Access-Control-Allow-Origin: *, so a normal cors fetch
    // works. It still fails when HA itself is served over https — the browser
    // blocks the http request as mixed content — hence the quiet catch.
    fetch(baseUrl + '/api/ble_keyboard/hosts', { signal: AbortSignal.timeout(3000) })
      .then(r => { if (!r.ok) throw new Error(); return r.json(); })
      .then(data => {
        // The active-host sensor is the faster and authoritative source; only
        // trust the poll's own idea of the active slot when that sensor is
        // absent, otherwise an in-flight response can undo a fresh switch.
        if (!this._hasActiveHostEntity && typeof data.active === 'number') {
          this._activeSlot = data.active;
          this._syncTargetToActive();
        }
        this._hostSlots = data.slots || [];
        this._hostDataAvailable = true;
        this._updateHostDisplay();
      })
      .catch(() => this._updateHostDisplay());
  }

  _updateHostDisplay() {
    if (!this._hostNameEl) return;
    this._fitHostInfo();
    // An armed Forget belonged to the host it was armed on, never the new one.
    const armed = this._forgetArm, now = this._shownHost();
    if (armed && (armed.peer !== now.peer || armed.slot !== now.slot)) this._disarmForget();
    this._syncForget();
    const peerLabel = this._peerHostLabel();
    if (peerLabel !== null) {
      this._hostNameEl.textContent = peerLabel;
      this._hostAddrEl.style.display = 'none';
      return;
    }
    const cfgName = this._configNameFor(this._activeSlot);
    const apiSlot = this._hostSlots.find(s => s.slot === this._activeSlot);
    this._hostNameEl.textContent = cfgName
      || (apiSlot && apiSlot.name) || ('Host ' + (this._activeSlot + 1));
    // Without device data there's nothing truthful to show, so the element
    // collapses rather than leaving a blank gap beside the arrows.
    const showAddr = this._config.show_mac && this._hostDataAvailable;
    this._hostAddrEl.style.display = showAddr ? '' : 'none';
    if (showAddr) {
      // identity is the address the host keeps across reconnects and is what the
      // host MAC sensor publishes; addr is what it happened to connect with and
      // rotates on Android. Prefer identity, fall back when it can't be resolved.
      // A slot marked as never advertising has no host and never will, so
      // neither an address nor 'Empty' is the truth about it -- 'Empty' reads as
      // a slot waiting to be paired.
      const noBle = apiSlot && apiSlot.broadcast === false;
      const addr = apiSlot && apiSlot.occupied && (apiSlot.identity || apiSlot.addr);
      // The host on the keyboard's USB port has a cable, not an address.
      this._hostAddrEl.textContent = apiSlot && apiSlot.usb ? 'USB' : noBle ? 'No BLE' : (addr || 'Empty');
    }
  }

  getCardSize() {
    return this._config && this._config.show_fkeys !== false ? 6 : 5;
  }

  // Sections-view sizing. 'auto' sizes the section to the keyboard's natural
  // height, the way it laid out before it declared any grid options; the key
  // rows still flex, so a taller size just grows the keys and a shorter one
  // scrolls. One grid row is 56px with an 8px gap, so n rows give 64n-8 px:
  // natural height is ~271px with F-keys, ~242px without.
  //
  // The bounds are left wide open — 1-12 columns, and 1-8 rows, 8 being as far
  // as HA's height slider goes. max_rows is deliberately absent: the slider
  // stops at 8 either way (rowMax falls back to the size picker's own `rows`),
  // but with no bound declared computeCardGridSize() applies no upper clamp, so
  // `grid_options: {rows: N}` in the YAML editor can go taller.
  getGridOptions() {
    return {
      columns: 12,
      min_columns: 1,
      rows: 'auto',
      min_rows: 1,
    };
  }

  // Enables the dashboard's visual editor; YAML editing is unaffected.
  static getConfigElement() {
    return document.createElement('ble-keyboard-card-editor');
  }

  static getStubConfig() {
    return { device: 'bluetooth_keyboard' };
  }
}

customElements.define('ble-keyboard-card', BleKeyboardCard);

/* ── Visual editor ───────────────────────────────────────────────────────
 * Prefers Home Assistant's own <ha-form> so the panel matches built-in cards,
 * falling back to plain inputs if ha-form isn't registered.
 *
 * `host_names` is a YAML list, so it edits here as one comma-separated field
 * and is converted back to a list on the way out (see setConfig / _emit).
 * ---------------------------------------------------------------------- */

// peer_hosts is a YAML list of mappings, and an editor field is a box of text:
// one linked keyboard per line, its fields in the order the YAML keys come in.
//   bedroom | 2 | Bed TV, Bed PC | Bedroom
// Trailing fields can be left off, and the host count fills itself in from the
// names when it is missing. A plain number is a count and anything else picks the
// hosts out, so one host picked by its number is written 3-3.
const hostSpecText = (spec) => {
  if (typeof spec === 'number') return String(spec);
  const t = (Array.isArray(spec) ? spec.join(', ') : String(spec ?? '')).trim();
  return /^[1-9]\d*$/.test(t) ? `${t}-${t}` : t;
};
const peerHostsToText = (list) => (Array.isArray(list) ? list : []).map((k) =>
  [k.peer || '', hostSpecText(k.slots || 0), (k.names || []).join(', '), k.label || '']
    .join(' | ').replace(/[\s|]+$/, '')).join('\n');

const peerHostsFromText = (text) => String(text).split('\n').map((line) => {
  const f = line.split('|').map((x) => x.trim());
  if (!f[0]) return null;
  const names = (f[2] || '').split(',').map((n) => n.trim()).filter(Boolean);
  const spec = f[1] || '', count = /^\d+$/.test(spec) ? Number(spec) : 0;
  const entry = { peer: f[0], slots: count || (hostSlotList(spec).length ? spec : names.length || 1) };
  if (names.length) entry.names = names;
  if (f[3]) entry.label = f[3];
  return entry;
}).filter(Boolean);

const KB_EDITOR_SCHEMA = [
  { name: 'device', required: true, selector: { text: {} } },
  { name: 'name', selector: { text: {} } },
  { name: 'zoom', selector: { number: { min: 0.25, max: 3, step: 0.05, mode: 'box' } } },
  { name: 'layout', selector: { select: { options: [
    { value: 'us', label: 'English (US)' },
    { value: 'uk', label: 'English (UK)' },
    { value: 'de', label: 'German' },
    { value: 'be', label: 'Belgian' },
  ], mode: 'dropdown' } } },
  { name: 'show_fkeys', selector: { boolean: {} } },
  { name: 'show_paste', selector: { boolean: {} } },
  { name: 'host_slots', selector: { text: {} } },
  { name: 'host_names', selector: { text: {} } },
  { name: 'peer_hosts', selector: { text: { multiline: true } } },
  { name: 'active_host_entity', selector: { entity: { domain: 'sensor' } } },
  { name: 'caps_lock_entity', selector: { entity: { domain: 'binary_sensor' } } },
  { name: 'show_mac', selector: { boolean: {} } },
  { name: 'show_forget_host', selector: { boolean: {} } },
  { name: 'host_url', selector: { text: {} } },
];

const KB_EDITOR_LABELS = {
  device: 'ESPHome device name',
  name: 'Card title (optional)',
  zoom: 'Zoom (1 = normal, 0.5 = half, 2 = double)',
  layout: 'Keyboard layout',
  show_fkeys: 'Show function key row',
  show_paste: 'Show paste bar',
  host_slots: 'Host switcher: how many hosts, or which — 1-3,5,7-10 (0 = hide)',
  host_names: 'Host names, comma-separated (optional)',
  peer_hosts: 'Linked keyboards, one per line: bedroom | 2 | Bed TV, Bed PC | Bedroom',
  active_host_entity: 'Active-host sensor (optional)',
  caps_lock_entity: 'Caps Lock sensor (optional, auto-detected)',
  show_mac: 'Show host MAC address',
  show_forget_host: 'Show forget host button (two taps to confirm)',
  host_url: 'Device URL (optional, auto-detected)',
};

class BleKeyboardCardEditor extends HTMLElement {
  setConfig(config) {
    this._config = { layout: 'us', show_fkeys: true, show_paste: true, host_slots: 0, show_mac: true,
                     show_forget_host: false, zoom: 1, ...config };
    // host_names is a YAML list but edits as one comma-separated field; show it
    // as text here and turn it back into a list in _emit().
    if (Array.isArray(this._config.host_names)) {
      this._config.host_names = this._config.host_names.join(', ');
    }
    // host_slots edits as text, so it can hold a list as well as a count.
    this._config.host_slots = hostSpecText(this._config.host_slots);
    // Same for peer_hosts, a list of mappings that edits as one line each. Home
    // Assistant hands every change back here, so what is being typed is left as it
    // is while it still says the same: a line half written would be tidied under
    // the cursor.
    if (Array.isArray(this._config.peer_hosts)) {
      const typed = this._peerText || '';
      const same = JSON.stringify(peerHostsFromText(typed)) === JSON.stringify(this._config.peer_hosts);
      this._config.peer_hosts = same ? typed : peerHostsToText(this._config.peer_hosts);
    }
    this._render();
  }

  set hass(hass) {
    this._hass = hass;
    if (this._form) this._form.hass = hass;
  }

  _emit(config) {
    this._config = config;
    // Hand the card a real list again — it expects host_names to be an array.
    const out = { ...config };
    // A plain number still means a count of hosts; anything else is the list of
    // hosts to show, and stays a string.
    if (typeof out.host_slots === 'string') {
      const t = out.host_slots.trim();
      out.host_slots = /^\d+$/.test(t) ? Number(t) : t;
      if (out.host_slots === 0 || out.host_slots === '') delete out.host_slots;
    }
    if (typeof out.host_names === 'string') {
      const names = out.host_names.split(',').map((n) => n.trim()).filter(Boolean);
      if (names.length) out.host_names = names;
      else delete out.host_names;
    }
    // peer_hosts edits as lines of text; hand the card its list back.
    if (typeof out.peer_hosts === 'string') {
      this._peerText = out.peer_hosts;
      const list = peerHostsFromText(out.peer_hosts);
      if (list.length) out.peer_hosts = list;
      else delete out.peer_hosts;
    }
    this.dispatchEvent(new CustomEvent('config-changed', {
      detail: { config: out },
      bubbles: true,
      composed: true,
    }));
  }

  _render() {
    if (this._rendered) {
      if (this._form) this._form.data = this._config;
      return;
    }
    this._rendered = true;

    if (customElements.get('ha-form')) {
      const form = document.createElement('ha-form');
      form.hass = this._hass;
      form.data = this._config;
      form.schema = KB_EDITOR_SCHEMA;
      form.computeLabel = (s) => KB_EDITOR_LABELS[s.name] || s.name;
      form.addEventListener('value-changed', (e) => this._emit(e.detail.value));
      this.appendChild(form);
      this._form = form;
      return;
    }

    this.appendChild(buildKbFallbackEditor(
      KB_EDITOR_SCHEMA, KB_EDITOR_LABELS, () => this._config, (cfg) => this._emit(cfg),
    ));
  }
}

// `getConfig` is a function, not an object: _emit() replaces this._config on
// every change, so a captured object would go stale after the first edit.
function buildKbFallbackEditor(schema, labels, getConfig, onChange) {
  const config = getConfig();
  const wrap = document.createElement('div');
  wrap.style.cssText = 'display:flex;flex-direction:column;gap:10px;padding:8px 0';
  schema.forEach((item) => {
    const row = document.createElement('label');
    row.style.cssText = 'display:flex;align-items:center;gap:8px;font-size:14px';
    const isBool = !!item.selector.boolean;
    const input = document.createElement(item.selector.select ? 'select' : 'input');
    if (item.selector.select) {
      item.selector.select.options.forEach((o) => {
        const opt = document.createElement('option');
        opt.value = o.value;
        opt.textContent = o.label;
        input.appendChild(opt);
      });
      input.value = config[item.name] ?? '';
    } else if (isBool) {
      input.type = 'checkbox';
      input.checked = config[item.name] === true;
    } else {
      input.type = item.selector.number ? 'number' : 'text';
      input.value = config[item.name] ?? '';
      input.style.flex = '1';
    }
    const text = document.createElement('span');
    text.textContent = (labels[item.name] || item.name) + (item.required ? ' *' : '');
    text.style.cssText = isBool ? '' : 'min-width:180px';
    if (isBool) { row.appendChild(input); row.appendChild(text); }
    else { row.appendChild(text); row.appendChild(input); }

    input.addEventListener('change', () => {
      const next = { ...getConfig() };
      if (isBool) next[item.name] = input.checked;
      else if (input.value === '') delete next[item.name];
      else next[item.name] = item.selector.number ? Number(input.value) : input.value;
      onChange(next);
    });
    wrap.appendChild(row);
  });
  return wrap;
}

customElements.define('ble-keyboard-card-editor', BleKeyboardCardEditor);

window.customCards = window.customCards || [];
window.customCards.push({
  type: 'ble-keyboard-card',
  name: 'BLE Keyboard Control',
  description: 'Full on-screen QWERTY keyboard for BLE Keyboard component',
  preview: true,
});
