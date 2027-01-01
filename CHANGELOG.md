# Changelog

All notable changes to this project are documented here. This project follows
[semantic versioning](https://semver.org/); releases are tagged `vX.Y.Z` and the
web control page shows the matching version badge.

## Unreleased

### Added
- **A host on the USB port.** On an ESP32-S3, one host slot can be the chip's USB port, plugged
  into a computer: a keyboard with media keys, a mouse, or both, over the cable. It works in a BIOS
  screen, wakes a sleeping computer and switches like any other host. Not yet tested on hardware.
- **Turn a TV on over Bluetooth.** A `wake:<name>` step sends the packet a TV waits for in standby,
  as its own remote does. `wake:listen` logs what that remote sends, to find the packet. Neither is in
  the firmware unless it is in the YAML. Not yet seen to turn a TV on.
- **Learn a TV remote's buttons.** `remote:learn` pairs the keyboard with a TV's Bluetooth remote for a
  moment and logs each button as the step that sends the same. A connected host stays connected. Only
  in the firmware with `remote_learn:` in the YAML.
- **A TV remote's own codes.** Some remotes, such as a Samsung of 2016, send codes only their TV knows, an
  app's own button included. With `remote_codes:` on the TV's host, as `remote:learn` logs it, `remote:<bytes>`
  presses them over the connection the keyboard already has. That host has no absolute mouse, and Forget
  Host gives it a new Bluetooth address, so that the TV takes the keyboard for a new device.
- **App buttons on a Samsung Smart Monitor.** It ignores its remote's codes from a keyboard, but opens four
  apps by key. The README has the `remote_codes:` line that adds those keys, with a Power that doesn't ask.
  The keyboard pairs from the monitor's Bluetooth menu as any other, and the monitor's own remote keeps working.
- **Show up as a TV's own remote.** For a TV that takes those codes from nothing else: `remote_identity:` on
  its host, as `remote:learn` logs it, gives the keyboard that remote's name, maker and advert there. A Samsung
  Smart Monitor then takes its remote's codes, but has to be asked by infrared to pair, and connects to one
  remote at a time.
- **A PC's CPU load and free memory**, from the PC Helper: `pc_cpu` and `pc_mem_free`, in %, on panels and
  pots, and as Home Assistant sensors for each PC. Off until `$Stats` is set in the new `pc_helper.bat`, to
  the seconds between readings.
- **Home Assistant buttons by name**: `ha_action:button.<name>` presses that button, as
  `ha_action:script.<name>` runs a script, instead of failing in Home Assistant.

### Changed
- **A custom remote style can be 5,000 characters**, up from 4,000, for a remote with many groups of
  keys. Long styles also take less memory to save and load than before. If you go back to older
  firmware, a style over 4,000 is hidden until you update again, and saving a new style there can
  replace it.
- **The Keyboard card's text size is one Aa button** instead of a list: each tap goes to the next
  size and shows it for a moment, then back to auto. A size picked from the old list still applies.
- **The Host Actions card stays on the host you are editing** when the keyboard changes host, instead
  of moving your edit to the new one, until you save or press the new Cancel under Save. Unsaved
  changes in its other panels hold it the same way.
- **A spare key named in a Host Action runs its own Host Action** instead of nothing, so
  `spare1 | delay:3000 | ok` on another key starts with what spare1 does on that host. The presets
  there list the host's spares. Other keys named in one are still the built-in keys, and two spares
  that name each other can't loop.

### Fixed
- **A host that connects and disconnects over and over.** The ESP32 keeps one pairing for each device, so
  pairing a device on a second host slot broke the pairing it had, and nothing said so. It is now turned
  away until its first slot is forgotten, and the log says which slot that is.
- **A host saved on the wrong slot.** One that paired or hung up just as you switched could be saved on the
  slot you switched to, and its own then showed empty while it was connected. Wrong addresses saved by
  an older version are put right.
- **A custom remote style could seem to have deleted itself, and then be lost.** When the keyboard was
  short of memory for a long style, the web page showed no custom styles, and saving another one went
  over it. The page now says it could not read them and keeps asking. Saving and deleting go by what the
  keyboard has at that moment, so they can't hit a style another browser saved either.
- **A restore cut off part-way lost the styles and icons it had not written back yet.** The old ones now
  stay until the new ones are saved. The page counts as it goes, asks before it is closed part-way, and
  skips icons the keyboard already has.
- **A key's size in a grid beside other sections, or in a group's panel**, set only its height. It
  now sets the width too, and the key is round unless given another shape; **fill** keeps the old
  look. A grid on its own line still stretches its keys across the remote.
- **A key with no size in a grid beside other sections** came out as narrow as its icon. It is now at
  least 48 pixels wide, as in a group's panel.
- **A key's text now follows its size in pixels.** Going from xl to 64 pixels made the label smaller, and
  a bigger key kept small text. With its text size left on auto, the label now grows with the key, as
  the icon does, and a long word stays inside it.
- **A key's own size in a grid was ignored** when the grid gives every key a bigger one, or one in
  pixels. The key's own now wins, as do its own shape and width, and the style builder shows what a
  key gets from its grid. Keys of different heights in one line are centred, as in a row.
- **Switching a key's size to pixels in the style builder changed its size** where its usual size is not
  48: the OK key of a cross d-pad or nav ring, a pot's middle key, media and colour keys. The size list
  now shows the size a key really is, and pixels start from there, as does the growth of its label.
- **A cross d-pad's OK key bigger than its arms** grew only in height, and a press on its lower edge was
  Down's. It now stays round, and is OK all over.
- **A nav ring's OK key** pressed Right, Down or nothing near its right and lower edges. All of it is
  now OK.
- **Keys of another size in an arrow pad** sat off centre, and bigger ones lay over each other. The pad
  now grows to fit them.
- **Keys in a group's panel ran into each other** when a grid had more columns than a narrow remote
  has room for. They now shrink to share it.
- **The style builder draws a group as wide as its panel opens**, instead of stretching its keys
  across the remote.
- **Pressing a key before the last one is let go**, as when typing with two thumbs, lost the first
  one on the on-screen keyboard and the web page's remote. On the cards a second finger could also
  leave a key or the scrolling repeating for ever, or a held key down. Each press now ends with its
  own finger, and one that turns into a scroll types nothing.
- **Ctrl, Alt, Win and AltGr on the German, Belgian and UK keyboards** pressed the wrong key: German
  Ctrl+Z was Ctrl+Y. The web page, the keyboard card and the macro editor's shortcuts now use the
  layout's own keys. A macro saved with a wrong shortcut needs it picked again.
- **Characters typed wrong**: a German `~` came with a space after it, a Belgian `` ` `` came out as
  something else, `[` and `{` were wrong on Linux hosts, and `¨` typed nothing.
- **Repeated text**: `repeat:` typed its text only once, or pressed the next key in the middle of it,
  and a double letter tapped quickly on the web page's keyboard could lose one.
- **Changing macros**: saving or deleting one while another ran could make that one carry on in the
  wrong text, deleting a macro above the one being edited put the edit in the wrong place, and a new
  macro typed after emptying an edit's boxes replaced the one that had been opened.
- **A macro or setting the keyboard could not store**, as when its storage is full, was shown as saved
  and gone after a restart, and deleting a macro then could leave others with each other's actions.
  The web page now says so and the old one stays, a restore stops there, and deleting a macro needs
  no free space.
- **A timer with several steps, set on a slot with no Bluetooth**, used that slot's Host Action for its
  first step only, and the active host's for the rest. Every step now uses that slot's, in a macro,
  an `if:` or an `again:` too, and a `stop:` one of its keys starts with is no longer late.
- **A Host Action could stop a macro it shouldn't**, when it began with a key whose own Host Action
  starts with `stop:`, though that step only presses the built-in key.
- **Saving at the moment a key runs**: a macro or Host Action saved just as it was pressed could run as
  scrambled text or restart the keyboard. So could a text entity that changed while it was being
  typed, and a panel's values read as they were updated.
- **The Host Actions card could miss a host change**, and stayed on a host visited by a group if Remote
  Style was opened during the visit.
- **Forget host could leave the pairing behind**, so a forgotten phone came back by itself.
- **`mouse_goto` on monitors that aren't in one straight row** could stop in the primary's corner or at
  an edge, as with a small primary under a row of bigger ones. It now finds its way over the monitors
  in the YAML, or the ones the PC Helper sees, and crosses only where they meet.
- **`mouse_goto` with the PC Helper** never learned a pointer more than twice as fast or slow as it
  expected, or one with Enhance pointer precision on, and stopped wide of the target. Now it gets
  there at any pointer speed, and is quicker once the first moves have shown it that speed.
- **A host with no `mouse_goto` calibration** used the one of the host before it after a switch.
- **Restoring a backup from a keyboard with more host slots** stopped part-way. The slots this
  keyboard lacks are now left out and named, and everything else goes in.
- **A config without any `button:`** failed to compile, with an error about `get_buttons`.
- **Hosts on the cards.** Tapping the host's name froze the dashboard on a card with only a linked
  keyboard's hosts, without its host 1. The visual editor turned hosts picked by number into a count,
  and rewrote the linked keyboards while they were being typed. A remote's panel could name the wrong
  host, and now changes as soon as the switcher does.
- **Smaller ones**: typing from the cards failed with a device name written with dashes, the mouse card
  ignored an acceleration of 0, stopping a search while its app opened still turned the screen
  keyboard on, a timer due while the keyboard was busy could no longer be cancelled by name, and the
  style picker could jump back to the old style just after a change.

## v1.24.0 — 2026-12-21

### Added
- **A guide for AI assistants**, `llms.txt`: the style, backup and YAML formats in one file an AI
  reads whole, so it can write or edit a remote style, a backup or a config. The README's first
  lines point AI assistants to it, so the repository's link is enough.
- **Screen keyboards with a bar that remembers**: a fourth choice for moving off a wide key, for apps
  whose Space, Delete and Clear sit in a bar along the bottom that goes back up to where the
  highlight came down.
- **Stop after a Space** for a screen keyboard, for apps that grey out keys once a word is typed:
  spelling stops after the first Space instead of pressing the wrong keys.
- **A text size for the keyboard's keys**: the web page's Keyboard card has a size list, kept per
  browser, and a remote's keyboard key with a Text size draws the keys it opens at that size, on
  the page and the Home Assistant card.
- **The hosts as a select entity** in Home Assistant: picking one switches to it, and a switch
  made anywhere else moves it to match.
- **YAML triggers for the hosts**: `on_connect`, `on_disconnect`, `on_host_switch` and
  `on_pair_refused`, on the main component.
- **IR codes.** With an IR LED and receiver on the ESP32, the web page learns codes from your
  remotes or takes pasted ones, and `ir:<name>` sends them from any key, macro or Host Action.
  The same hardware can also show up in Home Assistant as an infrared adapter. Not yet tested on
  hardware: the parts are on their way.
- **A PC Helper for Windows**, a tray app with nothing to install, tells the keyboard where the
  cursor really is, the monitor layout, the volume and the app in front. A move to an exact spot
  goes straight there and lands on it without calibrating, the Position Finder follows the real
  cursor, and panels, pots and `if:` can use the PC's volume and app.
- **Clicks on the PC without moving the cursor.** With clicks turned on in its PC Helper,
  `pc_click` clicks at a spot on the screen by sending the click straight to the window there:
  the cursor stays put, no host switch is needed, and a named app is clicked even under another
  window.
- **A macro that repeats itself.** `again:30s` in a macro runs it again 30 seconds later, as
  if pressed then, so one press keeps it going until its timer is cancelled.
- **Stopping a macro.** `stop:<macro name>` ends a macro that is running, waiting its turn or
  repeating, and `stop:all` stops everything that runs; a stop pressed while a macro runs no
  longer waits behind it. The web page has a Stop button while anything runs.
- **Groups that visit another host, or run anything.** A group of keys can switch the keyboard
  to another host while it is open and back when it shuts, or when the page or window it is open
  in closes, with keys pressed during the reconnect waiting for it, and can run a key of your
  choice as it opens and as it shuts. The remote keeps its style meanwhile, and the style builder
  sets all of it.
- **Monitors per host.** A host's own `monitors`, `screen_width` and `screen_height` in its
  `hosts:` entry replace the top-level ones while it is active, so computers laid out
  differently can share one keyboard. A host without them works as before.
- **A key for each host on the remote.** A remote key can switch the keyboard to one host, as
  tapping it in the host bar does, on the web page and the Home Assistant remote card. It shows
  the host's name and lights up while that host is active. The style builder lists the hosts by
  name.
- **Names for Host Actions.** Each host can give a Host Action a name, such as "Monitor on" for a
  spare key. It shows in Host Actions, the key lists, the macro presets and the style builder,
  and on a spare key a style leaves without a label, on the remote card too with a new text
  sensor. Copying a Host Action to other hosts takes its name along, and backups keep it.
- **Screen keyboards with pages.** A screen keyboard can describe an app's other pages of keys,
  such as the digits and signs behind its &123 key, and spelling changes page as the text needs.
- **Copying a screen keyboard to other hosts**, from its panel, as Host Actions are copied.
- **Panel lines that change colour.** A line can change colour with the number it shows, in
  steps such as red up to 10 % and green from 50 %, or take its colour from a source. A label can
  also be drawn in its value's size and colour instead of as a small grey caption. The style
  builder sets all of it.

### Changed
- **Works with ESPHome 2026.12**, which builds with ESP-IDF 6.1 by default. That ESP-IDF still
  drops a paired host's key each time it reconnects, so the fix that keeps hosts reconnecting covers
  it, as it does 5.5.6. It now also covers a pinned 5.4.5, and stands down on 5.5.7, which has
  Espressif's own fix.
- **15 KB more working memory on the original ESP32.** The Bluetooth controller kept it for Classic
  Bluetooth, which the keyboard never uses; it now goes to the heap at start-up.
  `release_classic_bt_memory: false` keeps it reserved.
- **Macros up to 1,000 characters**, from 255. All of them together stay within the memory 32
  macros could already take, so a few long ones fit where many short ones did. Older firmware
  drops a macro longer than 255 characters, and a linked keyboard needs this firmware to be sent
  one.
- **Recording into the middle of a macro.** Record puts its steps where the cursor was left in the
  action box, or on the end, with a wait before and after them. Recorded presses are now 500 ms
  apart, from 200.
- **A new panel line in the style builder** starts empty, with the cursor in its value box, so
  the down arrow lists every value the panel can show.

### Fixed
- **A group that visits a host** left Host Actions on the host it opened from, so that host's
  screen keyboards were the ones shown and tried. It now shows the host visited until the group
  shuts.
- **A macro started from a key** whose Host Action runs it sent its keys without their Host
  Actions, so a spare key in it did nothing. It now runs as it does when started by itself.
- **The Position Finder after a host switch** went on showing the previous host's goto scale, so
  calibrating there saved that host's scale onto the new one. It now reads the new host's.
- **A tab kept on a host's page** briefly drew the other host's style when a host was picked in
  the host bar.
- **Running out of memory just after a restart** with the web page open. A page reply that would
  leave the keyboard too little memory now waits a moment and the page asks again, and the panel
  values no longer briefly need twice their memory.
- **Switching hosts quickly** could run the keyboard out of memory and restart it, or leave a host
  that was still connecting stuck on a link the keyboard had dropped until a restart. One switch now
  waits for the last to finish (or for memory), and a tap made meanwhile replaces it; the host bar
  marks the host it is waiting for. The page's memory reserve went from 16 KB to 10 KB.
- **A group opened from the end of a row** could hang a row below its key when its own last row
  was too short to reach the key. It now opens upward from a key low on the remote and downward
  from one high up, sliding in from the edge when it has to.

## v1.23.0 — 2026-12-13

### Added
- **Restart a Windows PC** with the `restart` action. Like hibernate, it goes through the Run
  dialog, and an app with unsaved work still gets to ask first.

### Fixed
- **Host Actions keep working while another one waits.** During a Host Action's delay, the web
  page's press-and-hold keys and the keyboard's YAML buttons and automations did their built-in key
  instead of their own Host Action, and a YAML button's waiting Host Action did the same to every
  other key.

## v1.22.0 — 2026-11-28

### Added
- **Hosts can be named in the YAML**, with `name:` in their `hosts:` entry. The web page's host bar,
  the cards' host switcher and LCD panels show it ahead of a host-switch button's name, so a host
  needs no button to be called something. A `host_names:` there now says it belongs on the cards.
- **A host's Bluetooth can be set in the YAML**, with `advertise: false` in its `hosts:` entry, and
  switched from a button or macro with the `advertise:` action. Both the Host Actions tick and the
  action override the YAML until set back to its value or until a reflash changes it.
- **The style builder moves keys up and down** as well as sideways: a grid key to the cell above or
  below, and a key on the top or bottom line of its section into the nearest row or grid of keys.
  Keys in a column or an upright rocker now move up and down rather than sideways.
- **Label text sizes in remote styles**: a key's own label size, and one size for the captions over
  key columns, rockers, pots and sliders. In the style builder they are Text size on a key and Label
  size under Colours and size.
- **The style builder sets a grid's rows** beside its columns: more adds whole lines of new keys,
  fewer takes the last lines away.
- **Button Icons exports and imports all its icons as one list**, to copy them to another
  keyboard. Its Import also takes an exported style, adding just the icons it carries.

### Changed
- **Remote Style's JSON reference opens from a Docs button** beside the style box, instead of always
  showing under it.
- **A style kept in the page's address survives a typo**: a stray space or capitals no longer lose
  it, and it can follow the remote-only view's `#remote` as well as come before it. Adding `#remote`
  to an open tab's address now switches to that view at once, where it needed a reload.

### Fixed
- Remote Style's JSON reference no longer runs off the side of a phone's screen.
- The remote's typing box now empties after a paste when typing as you go, as it does after Enter.
- The style builder's left and right arrows moved a key of a rocker laid across the wrong way.
- A remote-only tab opened from a bookmark or a typed address no longer takes the remote out of the
  page in another tab, and closing one no longer closes another.

## v1.21.1 — 2026-11-20

### Fixed
- The Ctrl+A, Ctrl+C, Ctrl+V and Ctrl+Z picks in the macro editor's action list sent Shift
  instead of Ctrl, typing a capital letter. Macros already saved with one keep the wrong key until
  picked again. The docs' copy and paste examples had the same mistake.

## v1.21.0 — 2026-11-18

### Added
- **Touchpad gestures.** On a touch screen, two fingers dragged on the mouse pad scroll and two
  tapped right-click, three tapped middle-click, and a tap followed at once by a drag holds the left
  button for it. On the web page, the pad under the remote and the Home Assistant mouse and remote
  cards. The scroll direction can be turned round, and the mouse card can switch the gestures off.
- **Typing on an app's own keyboard.** For a TV app that ignores typed letters and wants its
  on-screen keys walked with the arrows: describe the keys once in Host Actions, and text is spelled
  on them. A new App search key opens the search of the app last opened and starts it, per host and
  per app. The keyboard cannot see the screen, so each has its own press speed. The way to an app's
  search can be recorded, as a macro is.
- **A macro step that runs only once in a while**: not again until a set time has passed, or a
  source such as a display's power has been switched on since. For a screen that asks only now and
  then, such as an app's profile picker. A restart of the keyboard counts as a run.
- **A choice of how much the Bluetooth stack logs.** `bluetooth_logs: errors` leaves out its
  warnings and frees about 27 KB of firmware space; `none` leaves out everything it logs and frees
  about 100 KB, for a board that is nearly full. Without the option it logs as before.

### Changed
- **The station a panel shows is remembered for each host**, where one was kept for the whole
  keyboard.
- **Recording a macro waits 750 ms after OK**, as it waits a second after Home, which it now also
  does on a tab showing a host's page.
- **The keyboard's text box types as you go when its auto box is ticked**, on the web page and the
  Home Assistant keyboard card, as the remote's typing box does: Enter, Tab and the arrows go to the
  host as keys. It used to type only a paste at once. Unticked, it still sends what you write whole.

### Fixed
- **Recording a macro missed the remote buttons set to press and hold.** Their presses went to the
  host around the recorder. While recording they now tap instead, as the on-screen keyboard's keys
  already did, so the host gets what the macro will replay.
- **A space after the colon no longer breaks running a macro by name.** It was looked for with the
  space in its name, and not found.

## v1.20.0 — 2026-11-12

### Added
- **A cross d-pad, a square nav ring and horizontal rockers for remote styles.** The cross draws
  the five navigation keys as one plus-shaped piece, as many remotes have them, and the ring can
  have square corners. Rockers can be laid across, − VOL +, one to a line, with a single key beside
  one. On the web page, the Home Assistant remote card and in the style builder.

### Changed
- **Monitor power advice for displays that stay connected in standby.** The README now covers a
  display that keeps Bluetooth on while it sleeps, as a Samsung monitor does since a recent firmware
  update: which state to branch on, and that any key but Power wakes it.
- **Install steps for Home Assistant's Marketplace.** From Home Assistant 2026.11 the cards install
  from the Marketplace, which replaced HACS, and the README now walks through it. HACS on older
  versions keeps a line of its own, and a HACS install carries over on upgrade.

### Fixed
- **A restart could crash while a linked keyboard wasn't answering.** Restarting — after an update,
  say — while still looking for a linked keyboard on the network crashed the keyboard on its way
  down, and the next boot reported it. The search is now closed off first. A search that ran out of
  time also took a little memory with it each time; it no longer does.

## v1.19.0 — 2026-11-02

### Added
- **Groups of keys on the remote.** A key opens a group of keys as a small panel where it sits, or
  over the whole remote, and the group shuts again once one of them is pressed — or stays up for a
  run of presses, such as a channel number. On the web page and the Home Assistant remote card,
  popped out included, and in the style builder.
- **The memory line in Host Actions shows the firmware too**: how much of its space the program
  takes, so you can see how close an update is to not fitting — and, on a board with more flash
  than its YAML names, how much of the chip is going unused.
- **Forget a host from the Home Assistant cards.** A button beside the host switcher drops the
  pairing for the host it is showing, as the web page's does. It is off until switched on in the
  card's settings and takes two taps, so a brush against a dashboard cannot unpair anything. Where
  the keyboard has not given Home Assistant that action, the button is greyed out and says why.

### Changed
- **A remote style can be up to 4000 characters**, up from 1500, so there is room for its
  groups. Styles are no longer copied into the keyboard's working memory (RAM) at start-up — they
  are read from its storage only when a page asks — which frees up to 12 KB of RAM.
- **Shorter log messages.** The wordier ones now say what happened and leave the explanations to
  the README, which frees about 2 KB of firmware space.

## v1.18.0 — 2026-10-23

### Added
- **Timers.** An action can run later — say a key that turns the monitor off in half an hour —
  without holding up other keys meanwhile. Set again it starts over, one can be cancelled, a panel
  can count down the soonest, and the web page shows them and cancels them. One set for a host that
  is no longer active visits that host to run, then comes back.
- **A touchpad on the remote.** A key opens the mouse pad, its buttons and scroll keys under the
  remote, on the web page and the Home Assistant remote card, popped out included.
- **Typing speed per host**, in YAML or Host Actions, so a fast computer takes a long paste quickly
  and a slow host gets more time. Typing keeps to the speed set, down to about 32 ms a character,
  and waits for a host's Bluetooth to catch up rather than leave a key held down.
- **The characters a host's layout lacks can be typed on Windows and Linux**, per host: Windows
  types anything in its Western code page as Alt codes, Linux any character through Ctrl+Shift+U.
- **The remote's typing box can be written in first.** With its auto box unticked, text waits there,
  phone corrections and all, until Send, Enter or Tab types it whole.
- **A style can set the layout of the keys its keyboard key opens**, from the builder, so the Home
  Assistant card draws a host's layout without a card setting of its own.

### Changed
- **Mouse movement merges while a host's Bluetooth catches up**, instead of piling up reports that
  hold the keyboard's memory until it runs out. On a link that keeps up, every move goes out as
  before.
- **The keyboard layout is saved per host.** The web page's picker saves it for the active host,
  and Host Actions sets any host's. A host with no layout of its own now goes back to its default
  instead of keeping the previous host's.
- **The remote's keyboard, typing box and touchpad can be open together.** Each key opens and
  closes its own, the box above the keys, on the web page and the Home Assistant remote card.

### Fixed
- **The keys a remote's keyboard key opens are square on a Home Assistant dashboard too**, as they
  already were popped out: the keyboard grows wider than the rest of the card where there is room,
  and its keys are drawn shorter on a card too narrow for that.
- **Text no longer loses the characters its host's layout has no key for.** Curly quotes, dashes,
  the ellipsis and accented letters on a US layout were left out of pasted and typed text; they now
  arrive as their plain equivalents.
- **Paired hosts keep reconnecting on ESPHome 2026.10.** Its ESP-IDF, 5.5.6, let a host reconnect
  once after each restart and refused it from then on. A failed or interrupted pairing also no
  longer costs a host its bond. A host that already gave up needs pairing once more.
- **Less likely to run out of memory just after an update or while hosts reconnect.** Looking up a
  paired host no longer copies the whole list of them each time.

## v1.17.0 — 2026-10-17

### Added
- **Keys that bring up a keyboard on the remote.** One opens the on-screen keys under the remote; the
  other opens a box that a phone's or PC's own keyboard types into, each letter reaching the host as it
  is typed. They come with the remote into its pop-out, which grows to hold them, on the device page
  and the Home Assistant remote card. The card gains a setting for the keys' layout.
- **Keys of any size.** A remote style can give a key its size in pixels instead of one of the four
  sizes, its icon scaled to match; the builder offers it beside them.
- **A Do Not Disturb key**, as an action and a remote key, for hosts that know it — Android 16 and
  later. The README also shows how to set an Android phone to sound, vibrate or mute through the Home
  Assistant app, which Bluetooth alone can't do.

### Changed
- **Room for 32 macros**, up from 16. Copying macros to a linked keyboard checks the room that
  keyboard actually has, so one on older firmware is still counted as holding 16.

### Fixed
- **A linked keyboard that is switched off no longer slows this keyboard's buttons.** While a page
  was open, each check on whether it was back held presses up for two or three seconds.

## v1.16.0 — 2026-10-09

### Added
- **Macros follow a tab onto a linked keyboard.** Tapped while the tab drives one, a macro runs on
  this keyboard and its keys go to the linked one's host, in order, its delays and typing kept. One
  that switches to a host by number still visits this keyboard's host and hands back after. An
  action does the same from YAML, Home Assistant or a Host Action. Buttons stay on this keyboard.
- **Macros can be copied to a linked keyboard**, ticked as Host Actions are for other hosts. It asks
  before replacing a different macro of the same name and says if one did not arrive. Both keyboards
  need this firmware.
- **Host Actions can be copied to a linked keyboard's hosts**: they join the hosts a copy can go to.
  It asks before replacing, as it does here, and checks they arrived. Only this keyboard needs the
  new firmware.
- **An open page shows Host Actions and macros saved elsewhere** — another tab, Home Assistant or a
  linked keyboard copying them over — within a few seconds, without a refresh.
- **A Galaxy Watch can pair.** A host slot can show up as an audio device instead of a keyboard, so
  a watch whose Bluetooth menu lists only audio devices finds it. Paired, the watch uses it as a
  keyboard, mouse and media keys, and its identity key can be read like any host's.

### Fixed
- **A macro that visits a host and comes back stays put when run on that host** instead of leaving
  for the host before it, and keeps the host connected instead of reconnecting it. A button or Host
  Action that switches to the host already connected leaves it connected too.
- **Text typed on a linked keyboard from a Home Assistant card or a macro keeps its `|`** instead of
  losing it and running what followed as an action.
- **The Host Actions copy button and the style builder's Undo and Exit no longer stay lit** after a
  press, nor turn up in the name the combo builder gives a macro.

## v1.15.0 — 2026-10-06

### Added
- **Remote styles can be built without writing JSON.** The web page draws the style being edited,
  copied from another or started new: click a key or a section to change it, add sections from a
  list and pick colours. The JSON box follows every change and the drawing follows the box.
- **A slider's thumb can be a fader cap** instead of a round knob. On the web page and the Home
  Assistant card alike.
- **A level can be any colour**: for the whole style, or one pot or slider. Unset, it is the same green
  on the web page and the Home Assistant card, where it used to follow the dashboard theme, and it no
  longer takes the lit-key colour.
- **Host Actions can be copied to other hosts**: tick the ones to copy and the hosts to copy them to.
- **The Home Assistant remote card can pop out** into a window of its own on a desktop browser, on top
  of other windows where the browser allows. Like the device page's, the window shows just the
  remote, unless the card's border is turned on or its host switcher shows. The name and switcher
  line can be left out of the window, the switcher then staying on the dashboard's card. It says so
  when Home Assistant has disconnected the dashboard behind it, and offers to keep it connected.
- **The remote card's host switcher can be turned off** in its settings. The card still follows
  the active host, which hiding it by host count did not.
- **The web page can be reached through Home Assistant** from outside the house, to set up a
  keyboard on another system over Nabu Casa. It works behind a proxy's path now, accepts the longer
  requests a proxy sends, and Home Assistant can show it without turning framing on. The README
  has the setup.

### Changed
- **The keyboard holds 8 custom remote styles**, up from 6.
- **A preset goes in where the cursor is** in a macro, Host Action or on-connect action, instead of
  always at the end.

### Fixed
- **No pale line down the edge of a popped-out remote** on a scaled display.
- **A remote card's panel naming the active host changes with the host**, instead of showing the
  previous one until something else in Home Assistant changed.
- **Restoring a backup now says it replaces remote styles** and each host's remote button
  settings too; it always did, but the question before it left them out.

## v1.14.0 — 2026-10-02

### Added
- **The keyboard can tell when a paired phone is nearby.** With `presence_scan: true` it listens
  for its paired hosts and recognises each by its identity key, so a phone's changing address is
  no obstacle — or, if chosen under Identity Key (IRK) in Host Actions, a host without one by its
  fixed MAC. New `presence`, `presence_count` and `presence_rssi` sensors bring that, signal
  strength included, to Home Assistant and `if:`, and a tick box there marks a host's button on
  the web page with a green dot each time it is heard.
- **A full example config** with every feature switched on, for five hosts, linked from the README.
- **Remote styles can have pots and sliders.** Turn a pot or drag a slider; each step presses an
  action, and a pot's middle is a key. Either can follow a level, such as a TV's volume from Home
  Assistant, and set one like a pot, by sending the presses to get there. A new side-by-side section
  puts one between the volume and channel keys. On the web page and the Home Assistant card alike.
- **Rocker keys can be sized**: a width, and a height for each half. Unsized, a rocker is now as
  wide as its keys, so smaller keys make a narrower one.
- **A Host Action can take a number.** Put `{value}` in it and `spare12=40` runs it with 40 there,
  so a pot can set a Home Assistant light's brightness or a fan's speed in one call — one spare per
  pot.

### Fixed
- **A popped-out remote could close itself just after opening** and drop back into the page: a
  window still loading was taken for one that had gone.
- **A rocker whose keys a host hides now goes from the web page**, as it already did from the
  card, instead of leaving an empty pill or a gap.

## v1.13.1 — 2026-10-01

### Fixed
- **A long paste could restart the keyboard.** It went to the device all at once and needed one
  large block of memory; the web page now feeds it in as it types, and a paste's memory is no
  longer kept until the next restart.
- **Switching host no longer sends unfinished typing to the next host.** What was still waiting to
  be typed is dropped, and a paste in progress on the web page stops.
- **In a macro, the step after typed text waits for it.** A Tab, an Enter or a host switch after
  `string:` used to land in the middle of the text.
- **Long macros on the keyboard's own YAML buttons no longer restart it.** Pressed from Home
  Assistant, a few seconds of `delay:` or `repeat:` used to trip the watchdog.
- **Two host switches in quick succession could flood the log** with advertising timeouts until the
  next switch to a Bluetooth slot.
- **Remote panels now follow a host switch made while no host is connected.**
- **Caps Lock is held long enough for macOS**, which ignores very short presses.
- Keys set to press and hold no longer show the long-press dot.

## v1.13.0 — 2026-09-29

### Added
- **Caps Lock shows where you type.** When the host has Caps Lock on, the web page shows a CAPS
  tag and its keyboard lights Caps and shows capitals; the keyboard card does the same from the
  `caps_lock` sensor. New `caps_lock:on`, `caps_lock:off` and `caps_lock` actions set or tap it.
- **A host can run an action when it connects.** Set it in Host Actions: it runs whenever that host
  connects and is ready — after a switch, a reboot or a wake — but not twice within 30 seconds, nor
  while a macro is visiting it. Saved on the device and included in backups.
- **Remote keys can have a second action on a long press.** A Host Action named after the key with
  `@long` runs when the key is held for half a second; a tap still does its usual job. Such keys show
  a dot. On the web page and the Home Assistant card alike.
- **The paired sensor can follow one host slot.** With `slot:` it is on only while that slot's host
  is connected, so a monitor or TV that drops Bluetooth in standby can drive `if:` and `lit:`
  directly, with no template sensor in between.

### Fixed
- **Text typed while the host has Caps Lock on came out in the wrong case.** Macros, paste,
  `send_string` and the on-screen keyboards now type what was asked for on Windows, Android and
  Linux. On a Mac or iPad, start with `caps_lock:off`. The lock sensors now clear when a host
  disconnects instead of showing the last host's state.

## v1.12.0 — 2026-09-23

### Added
- **Remote keys for switching hosts, and a few more.** Previous, next and last host can sit on the
  remote itself, alongside new Backspace, Brightness Up/Down, and separate Play and Pause keys. Each
  can be remapped per host like any other key. On the web page and the Home Assistant card alike.
- **One page can drive a second keyboard.** List it under the new `peers:` and its hosts appear in a
  bar of their own; tap one and that keyboard switches to it, and the remote, keyboard, paste box and
  mouse drive it. For hosts one keyboard's Bluetooth can't reach. Macros reach it with
  `peer:<name>:<action>`, with presets for it, and new remote keys step through both keyboards'
  hosts.
- **Import takes a whole Export all list.** Paste every custom style from one keyboard into another
  keyboard's Remote Style box and one press saves them all, icons included — the way to give a linked
  keyboard the same remotes. Styles are matched by id: known ones are replaced, new ones added,
  nothing is deleted, and a list that would not fit is refused before anything is written.
- **A card's host switcher can show only the hosts you want.** `host_slots` still takes a count, and
  now also a list by the numbers the switcher shows — `'1-3, 5, 7-10'` — so a dashboard can carry
  three of ten paired machines. `host_names` line up with the hosts shown, and a linked keyboard's
  `slots` takes the same list.
- **A dashboard card can cover both keyboards.** List a linked keyboard's hosts under `peer_hosts`
  and the card's arrows carry on from this keyboard's hosts into that one's, with every press
  following whichever host is selected. Tapping the host name jumps a whole keyboard at a time, and
  a card with no hosts of its own drives only the keyboards listed.

### Changed
- **The firmware is about 60 KB smaller.** The control page is stored without its comments and
  indentation.
- **Loading the web page is easier on the keyboard's memory.** It asks for its styles, button list
  and logos one at a time instead of all at once.
- **Remote Style's two rows are dropdowns.** This host and This tab still step with − and +, but the
  name between them opens the whole list, so a style can be picked directly instead of stepped to.
- **The host switcher on a card sizes itself to its longest host name**, instead of a fixed width
  that cut off anything past about ten characters. Still one width for the whole set, so the arrows
  stay where your finger left them.
- **The web page says whether the radio is calling.** The badge still reads Connected or
  Disconnected — that is the question it answers — but hovering it says whether the keyboard is
  advertising and waiting for the host or has gone silent, and `/status` reports it.

### Fixed
- **A host could be left waiting after a quick run through the hosts.** Switching again within two
  seconds could restart the new host's advertising while it was reconnecting, and an Android phone
  then waited to be connected by hand. A keyboard that should be connectable but has gone silent now
  starts advertising again by itself.

## v1.11.0 — 2026-09-19

### Added
- **A tab can keep the remote on one style.** Chosen on the page or given in the address, it holds
  whatever host is active, so a wall tablet shows the same remote all day while another tab — even
  on the same computer — goes on following the host. Nothing is stored on the device; a bookmark or
  home-screen shortcut keeps it.
- **A tab can show a host's page without switching to it.** Its keys run that host's Host Actions
  and any it leaves unset reach the active host, so a slot that never advertises becomes a tablet's
  own programmable remote. A new action does the same from a macro or a button.
- **Rectangular keys, and a grid section.** Two new button options make keys share a row's width
  and set their height; a grid section lays out equal rectangles in columns, saying the layout once
  so each key is just its action and name — a page of 32 named keys fits a stored style easily. On
  the web page and the Home Assistant card alike.
- **32 spare keys, and 48 Host Actions per host.** Double the spares, so a tablet page can hold a
  full grid of programmed keys, and room on one host to program every one of them.
- **Logos can be drawn larger without a larger key.** A new button option sets the icon's height,
  for logos that read small at the size their key gives them. On the web page and the Home Assistant
  card alike.
- **A key size between small and normal.** For rows that need to fit a little more without dropping
  to the smallest keys.
- **The nav ring can be sized.** A style sets the ring's diameter and its centre button's, and its
  arrows and centre take the same size options as any key, staying centred whatever their size. On
  the web page and the Home Assistant card alike.

### Changed
- **Recorded macros wait a second after Home and 200ms after anything else**, instead
  of half a second everywhere. This can be edited after the recording.

### Fixed
- **Refreshing the web page no longer reboots the device.** A page load could run it out of memory,
  most often while reading logos, styles or the button list. Responses are sent without copying them
  first, logos are read one at a time, and anything the device has no room for is put off and asked
  for again rather than crashing.

## v1.10.0 — 2026-09-14

### Added
- **The remote can show a small screen.** A style may place an `lcd` section carrying a few
  label-and-value lines — temperature, what is playing, which host is live — on the web page and on
  the Home Assistant card alike. Values beginning `@` are the keyboard's own and need nothing
  configured; anything else names an entity listed in the component's new `sources:`, which the
  device reads and formats itself, or a Home Assistant entity named on the card. A panel can be
  specified the way a real display is — so many characters across by so many lines down, in its own
  colours — and each line takes size, justification and colour tokens like a button's.

- **A button can follow real state instead of guessing.** `if:<source>: a || b` branches on something
  the device actually knows, so a power key stays right even when the monitor is switched off by its
  own remote — the case `alternate:`'s blind counter gets wrong. A `lit:<source>` token lights the key
  while that source is on, in the style's colour or its own. Sources now take `binary_sensor:` entries,
  which a `homeassistant` platform sensor can point at anything Home Assistant knows.

- **A panel can say which button was just pressed.** `@last` names any press and `@station` only the
  spares, so a volume tap doesn't wipe which station you chose — both named the way the current style
  labels the key, so a spare labelled Netflix reads "Netflix". A new `lcd:<text>` action writes
  whatever you like to an `@msg` line, which chains onto the key that does the work.

- **A sixth built-in remote style, the first with a screen.** A slab with a nav ring and rockers whose
  display names the active host and says whether it is connected, over eight spare keys that each
  name a logo and wait for per-host overrides. It reads values the firmware always has, so it says
  something useful the moment it is picked, and each key shows its label until its logo is imported.

- **A button can show a logo.** Paste a logo's SVG into the web page and it is converted there into
  plain shapes and stored on the keyboard; a style then puts it on any key by name, with the label
  kept as the tooltip and as the fallback. Nothing in the pasted file survives except shapes and
  colours. Exported styles carry their logos, so the Home Assistant card draws them too.

- **A host slot can be told never to advertise.** Untick it in Host Actions and the slot keeps its
  style, overrides and place in the switcher while the radio stays quiet — a universal-remote page
  whose buttons drive Home Assistant rather than a host. It shows as No BLE instead of a connection
  state, and because the setting lives on the device it needs no reflash and survives a restore.
  Keys that were never overridden have nowhere to go on such a slot and do nothing.

- **A button can be an app tile.** A `squircle` token gives a key the rounded-square shape TV
  launchers draw apps in, and pairs with a colour, a size and a logo.

- **Host Actions shows free memory.** RAM now, its lowest since boot and the largest free block,
  plus the storage left for macros, styles, icons and pairing keys.

- **One button can now step through the hosts.** `switch_host:next` and `switch_host:prev` move one
  slot forward or back and wrap around at the ends, so a physical button, a macro or a per-host
  override can rotate through the paired machines without naming a slot. Until now that cycling
  existed only as arrows on the Home Assistant cards, computed in the browser. Unpaired slots stay
  in the rotation, and a single-slot setup ignores it rather than dropping its link.

- **A macro can visit another host and come back.** A new step returns to whichever host was active
  before the last switch, and another holds the macro until the new host is ready for keys instead of
  guessing a delay. If the host never connects the macro carries on, so the return still happens. The
  remote is left alone while it runs: a host switch made inside an action re-skins the remote once
  that action has finished, so a visit that comes home never changes the style at all.

### Fixed
- **A long or deeply nested action no longer reboots the device.** Action strings ran on whichever
  task asked for them: the web server's, with 4352 bytes, where a chain measured seven frames deep
  with 52 left; or the loop, where a Home Assistant card firing Wake-on-LAN ten times spent about ten
  seconds in `delay:` and tripped the task watchdog. Both now hand the string to a task of the
  component's own, which has room for the frames and blocks nothing while it waits.

- **The popped-out remote is the width its style asks for.** It sized its window from the widest row
  rather than from the style's own width, so a style stating one drew narrower there than anywhere
  else — and a remote too tall for the screen was shrunk on both axes, throwing that width away
  again. Height that does not fit now scrolls, and all three surfaces measure alike.

- **Button faces fit the same on the Home Assistant card as on the web page.** Keys on the card kept
  the browser's own side padding, so a label or logo had 12px less room than the same key on the page
  and logos drew visibly smaller.

- **The Home Assistant remote now draws the same size as the web page's.** The page resets box-sizing
  globally, which never reached the card's shadow root, so every border and padding landed outside
  the width a style asked for and the whole remote came out wider. A style with its own width now
  measures identically in both places.

- **A remote on top of another window keeps up with the device.** A picture-in-picture remote is
  drawn from the page that opened it, and that page stopped polling whenever its tab was in the
  background — which is exactly when a floating remote is being used. Lit keys, panel values and the
  host bar sat frozen until the tab was looked at again. A pop-out in a window of its own was never
  affected.

- **A crowded panel no longer loses the values you declared.** A Home Assistant state holds 255
  characters, and what did not fit was whatever came last — usually a source, since the keyboard's own
  `@` values go in first. Sources now keep their place, and `@host`, `@slot` and `@mac` are first to
  go because the card derives those itself. The log names anything else left out, once rather than
  every second, and stays quiet where nothing is actually lost.

- **Backing up with custom styles no longer churns the heap.** The size estimate the backup reserves
  from left the styles out entirely, so a device holding several of them grew the document by
  repeated reallocation instead — on the one heap that has the Bluetooth stack in it.

### Changed
- **A host takes 32 action overrides instead of 8.** A slot with Bluetooth turned off needs an
  override on every key it uses, and there are sixteen spares. Overrides across all hosts share a
  size limit so several full ones cannot exhaust memory, and a full slot now saves reliably.

- **`lcd_sources:` is now `sources:`.** It feeds panels, `if:` branches and button colours, so the
  name no longer fits. Renamed before release rather than after; anyone on a dev build renames the key.

- **Exported styles wrap their longest sections.** A section too wide for the box now breaks between
  whole groups instead of running off the side, so an app row or a display panel is a short stack of
  lines that can be moved or deleted one at a time. Short sections still print one per line.

- **Each card reports its version.** The keyboard card shows it beside its name on the dashboard; all
  three print it to the console and carry it as `data-version`. It comes from the query string the
  importer used, so it is the build the browser actually holds rather than one written into the file.
  The remote card also warns when it and its style catalogue disagree — a half-updated install.

- **A card that rejects a style now says when it is the out-of-date one.** The cards and the firmware
  update separately, so a style using something newer than the installed cards was reported as though
  the style were wrong. Any "unknown" verdict now adds a line naming the cards as the thing to update.

## v1.9.0 — 2026-09-12

### Added
- **The host list shows when a slot has no pairing key.** Such a host needs pairing again from its
  own side; nothing has to be cleared on the keyboard first.

- **A remote style can scale its buttons.** Add `"zoom": "1.25"` to a style's theme and the whole
  remote grows by a quarter — buttons, their icons and labels, the gaps between them, the d-pad and
  the rockers, all together, so a layout that was tuned to fit still fits. Values below 1 shrink it.
  It is deliberately one control rather than a button-size setting: the several button sizes are
  tuned against each other and against the gaps. `maxw` is measured before the zoom, so it scales
  with everything else.

- **Keys repeat when held on the Home Assistant keyboard card too**, the same way and at the same
  thresholds as the device's own page. It goes through the existing `run_action` service, so it
  works on an https dashboard and needs no new services. Keys now fire when you let go rather than
  when you press — a held key has to put itself down on the host, and a tap already sent on the way
  down would type twice. A new `hold:string:<character>` action makes this reachable from macros and
  automations as well.

- **Keys on the web page's keyboard now repeat when held.** Hold one — about a fifth of a second
  with a mouse, about half with a finger, because a tap by hand lasts far longer than a click — and
  the device leaves it down on the host, which repeats it at whatever delay and rate its own
  keyboard settings use, per host and without the page sending anything meanwhile. Anything shorter
  is ordinary typing and is unchanged. Modifiers and Caps Lock don't repeat, and neither do
  dead keys; those still type once. A held key is lifted if the page is closed, hidden or interrupted.

- **Macros can be recorded by performing them.** Start recording from the Macros card, press the
  buttons you want on the remote, keyboard and mouse pad, and stop — the action string is written for
  you. Typing merges into one step, held buttons record once, and presses are spaced by a fixed
  delay, so the result is what you meant rather than a literal transcript. The popped-out remote
  records too. Recording happens in the browser, so the device is unchanged.

- **Macros can now be run by name from YAML and Home Assistant.** Running one by its `[0]`, `[1]`
  index still works, but those indices shift when a macro above them is deleted, so an automation
  could silently start running a different macro. A name doesn't move, and one that no longer exists
  is logged instead of guessed at. Deleting a macro that renumbers others now warns in the log and
  in the web UI's confirmation.

- **Any automation trigger can run an action string without a lambda.** The new
  `espidf_ble_keyboard.run_action` takes the same strings a button does — a macro name, a named
  action, or a multi-step sequence — so a GPIO key, sensor threshold or schedule can drive the
  keyboard directly. Templatable, for picking the string at runtime.

- **The battery level reported to the host can now be a real one.** The Battery Service was always
  advertised but had nothing feeding it, so every host showed a fixed 100%. Point the new
  `battery_level:` option at any sensor reading 0–100 and the host's Bluetooth settings follow it,
  with a `set_battery_level` action and Home Assistant service for levels that don't come from a
  sensor. USB-powered builds should leave it unset.

### Changed
- **Reloading the page no longer flashes the wrong remote.** It drew the full default remote first
  and swapped to the host's own style once two requests had come back, so every refresh showed a
  remote that host does not use. The page now comes up in the style it last drew and only redraws if
  the device disagrees — which it does after a host switch made while the page was closed. A style
  you have never loaded before waits a moment rather than showing the wrong one.

- **The control page is compressed, freeing 170 KB of flash and loading much faster.** Stored raw it
  was the largest single thing in the firmware — 15% of the image — and the device had to push all
  243 KB down the wire on every load. It is now gzipped into the build and served that way, which
  takes a `web_control: true` build from 86% of the flash partition to 77%. Browsers handle this
  transparently; `curl` needs `--compressed`. The page itself now lives in its own `web_page.html`.

- **Remote styles are now edited in front of you.** The remote redraws from the style box as you
  type, so a layout is seen before it is saved and nothing reaches the device until you import it.
  Exported styles print one section per line instead of one word per line, the box is monospaced
  and takes a tab, a trailing comma is forgiven rather than rejected, and an error that remains
  says which line it is on and puts the cursor there.

### Security
- **Another website can no longer make your browser drive the keyboard.** The control endpoints
  take their parameters in the query string, which is the one shape a browser sends to another
  host without asking permission first — so any page you had open could have typed on your paired
  computer, whether or not it could read the reply. Such requests are now refused, using a marker
  the browser sets and page scripts cannot fake. Command-line and Home Assistant callers are
  unaffected, and so are the dashboard cards. On an untrusted network, web server authentication
  is still what actually protects the device.

- **Two ways around that refusal are now closed.** The control page can no longer be put inside a
  frame on someone else's site, where a click meant for their page would have landed on your
  keyboard. And a request addressed to a name this device does not answer to is refused, which
  stops a website pointing its own domain at the device to make its requests look local. Its
  address and any `.local` name always pass; anything else can be named in the config, or the
  check turned off.

- **A nested action string can no longer crash the device.** Repeats and alternates run inside one
  another, and nesting multiplied rather than limited them, so a single request could recurse
  further than the web server had stack for and reboot the device before typing anything. Sequences
  are now bounded at a depth far past anything written by hand.

- **The settings export is no longer readable by other websites.** It carries every macro,
  override and paired host address in one document, and was readable by any page you had open. It
  is now treated like the identity key. Backups from the page itself and by command line are
  unchanged.

- **A style can no longer make the remote load anything from another host.** Values were only
  checked when a style was imported, so one arriving from the device's own storage, from a restored
  backup, or from the last-used copy in the browser skipped the check entirely. They are checked
  when drawn as well, and two spellings that slipped past before are now caught.

- **Fixed a login prompt that would not go away once the page had a password on it.** Reopening a
  phone browser could bring the page back from its cache without asking the device for it, so
  nothing ever logged in — and every background request the page made was challenged separately,
  stacking one prompt behind another. The page is no longer stored, so reopening it asks the device
  properly and signs in once. This costs nothing: it was already re-fetched on every load.

- **The build warns about what it cannot protect.** A restart, factory-reset or safe-mode button
  left on the page is named when you compile, so you can decide whether to hide it — and so is a
  control page that no password can be put on, because the config has no web server section for one
  to go in.

- **The page can be put behind a username and password, which the docs previously denied.** The web
  server's own authentication covers this page and every endpoint it serves — four places said
  flatly that it could not be protected at all. Command-line and automation callers need credentials
  once it is on, and the examples now say so.

### Fixed
- **A host could lose its pairing on its own and need pairing again.** The keyboard asked for
  encryption on every reconnection, which starts a fresh pairing even when both sides already
  hold a key. If the link dropped while that was open, the stack discarded the pairing. The
  keyboard now leaves encryption to the host once bonded.

- **Hosts that rotate their Bluetooth address were reported as unpaired.** The check only
  compared against the address a slot last saw, not the host's stable identity.

- **A dropped connection no longer discards a working pairing.** Only a host that reports the key
  as missing clears it now.

- **A popped-out remote fills its window, instead of leaving a strip of background around it.** The
  remote used to sit two pixels clear of the top and bottom and now meets them; the window is sized
  from what it actually has to hold rather than from those two pixels, which the always-on-top window
  never had — and which it opened too tall by, coming right only once you pressed something, since a
  window of that kind will not resize until you do; and the last few pixels of any rounding are
  covered by the remote's own colour rather
  than chased with another resize, which used to walk the window across the screen. A vertical
  scrollbar also sits *inside* the window's width, so a window asked for exactly the remote's width
  handed it fifteen pixels less — the app row wrapped, that made the remote taller, and the scrollbar
  it raised never went away. That width is now asked for on top.

- **The popped-out remote stays open on a phone instead of closing itself the moment it appears.** The
  page kept an eye on the window it had opened and took the remote back when that window looked
  closed — but a phone opens it as a tab and stops answering questions about it, so it looked closed
  while it was plainly on screen, and the window then read the remote being taken back as the Pin back
  button and shut itself. The window now says it is alive, and that is believed over how it looks; one
  that really has gone is still noticed within a few seconds. The Pop out button also no longer sticks
  after a blocked pop-up, and on a touchscreen it opens on the tap rather than on the press.

- **The popped-out remote sits in the middle of its window at any zoom.** It is drawn at whatever
  zoom the page is set to, and it grew from the top-left corner, so every step above 100% slid it
  further to the right — at 200% it was half a window off, with its right edge past the window. It
  now grows from the top centre, which is what that window wanted all along: unlike the page, it
  cannot be panned, so there is nothing to keep against the left edge. Unchanged at 100%.

- **Saving a longer macro no longer fails with an error about header fields.** Everything the page
  saved travelled in the URL, which shares one buffer on the device with the browser's own headers —
  so a macro of around 130 characters was refused before it ever reached the device on a phone, while
  the same macro saved fine from a desktop. Saves now travel in the request body, which has a budget
  of its own. Long hidden-button, hold-to-repeat, paste and custom-style saves were at the same risk.

- **Host addresses are no longer cut off on a phone.** The host list was laid out in a fixed five
  columns, which suits a desktop window but leaves a phone about sixty pixels per entry — half what
  an address needs — so every one was clipped mid-way. The column count now follows the width, so a
  phone wraps onto more rows and each entry ends up the same size, and as readable, as on a desktop.

- **Zooming past 100% no longer puts part of the page out of reach, or shrinks itself back on a
  phone.** The page grew outward from its centre, so its top and left ended up somewhere no browser
  will scroll to. It also widened the document as it grew, which made a phone set to "desktop site"
  re-fit the whole layout to the screen — the steps felt tiny and there was nothing to pan. Zooming
  now happens inside the page rather than by making it wider: the top-left corner always stays put,
  and you can pan across at any zoom. Nothing changes at 100%.

- **Pressing a second key while holding one now lifts the first.** Only one key's worth of state was
  kept, so a second finger — two thumbs on a phone is the ordinary way to use this — left the first
  key down on the host, repeating underneath whatever was typed next, until that second key was let
  go. Pressing the held key again did nothing, which is why it seemed to need some other key pressed
  before it would work.

- **A key whose release went missing no longer goes quiet, or drags another key along.** The device
  drops a keycode it is already holding — from a second hold and from an ordinary tap alike — so one
  lost request left that key doing nothing until something else released it; and a left-over
  *different* key was worse, riding along in every later report, so holding an arrow to move the
  cursor and then pressing Space sent the space with the arrow still down under it. A press from the
  on-screen keyboard now lifts whatever it finds still held, with a gap so the host registers the
  lift instead of batching it away with the press. The release is also retried, and opening the page
  clears anything a previous session left behind. Holding a key no longer gives up when the mouse
  moves a few pixels either, which is what stopped long presses part-way through.

- **The log is quiet again while a web page is open.** The web task's stack probe printed a line for
  every request, and the page polls a few times a second, so simply having it open filled the log at
  the default level. The measurement still runs on every request, but only a *new* low is logged, and
  only once it is low enough to be worth knowing about — once the headroom is low it is low on every
  request, and repeating that is how the warning became its own kind of noise.

- **The host buttons no longer vanish until the page is reloaded.** One request the device was too
  busy to answer hid the whole bar, and because the answer that followed was identical to the last
  one the page skipped the work that would have drawn it again — so it stayed gone for the rest of
  the session. A dropped request now leaves the buttons where they are, and a bar that never got to
  load appears on its own as soon as the device replies.

- **Switching to a style you authored yourself no longer flashes the default remote first.** The
  host bar names the style before the styles themselves have been read, and an unknown name fell
  straight back to the built-in default — so the full remote was drawn over the right one and taken
  away again. It now waits for the styles to arrive, and only treats a name it still cannot find as
  one that was deleted.

- **An always-on-top remote no longer resizes itself every time you click the page.** The window
  catches up to the remote's size on a click, because that is the only moment it is allowed to — but
  it went on asking for a size the window had already declined, six times per click, so working in
  any card made it twitch and flicker a scrollbar in and out. It now asks once and remembers the
  answer; a style that genuinely changes shape still fits the window as before.

- **The remote on the web control page now answers the keyboard.** A button keeps focus once you
  click it and lights up when you press space, exactly as a tap does — but a press was only ever
  read from a mouse or a finger, so nothing was sent and the lit button looked like it had worked.
  Space and enter now send it, repeating and holding the same way the button does on screen.

- **Restoring a backup too soon after opening the page no longer skips most of it.** The restore
  worked out which host slots to write by reading the Host Actions picker, so if that card hadn't
  finished loading it found none and quietly skipped every per-host step — overrides, hidden
  buttons, repeat, hold and remote styles all left as they were — while still reporting success,
  and while having already cleared the stored custom styles. It now asks the device which slots
  exist, and stops with a message if it can't find out.

- **Host switching and forgetting now refuse a slot the device doesn't have.** Both answered
  success for any slot number, doing nothing for most of them — but certain values folded back
  into range and quietly acted on a different host than the one asked for. Worse, forgetting
  checked against the maximum number of slots rather than the number you configured, so a slot
  beyond your setting could have its stored pairing erased. Both now refuse anything out of range.

- **The web page no longer runs the device short of network connections.** Loading it opens several
  at once, and the pool they come from was sized without counting the page at all — so a refresh
  could use up every one, leaving the device refusing connections and the browser waiting on
  retries until things settled. The component now reserves what the page needs. A value you set
  yourself still takes precedence, and the extra costs 128 bytes of memory.

- **A too-large mouse movement no longer sends the pointer the other way.** Asking for more travel
  or scroll than a single report can carry wrapped around, so a large positive value arrived as a
  negative one and the pointer went backwards. Values are now capped at the maximum instead. The
  web page already stayed inside the limit, so this only affected controlling the device directly.

- **A mistyped pointer-position request now fails instead of doing something else.** The position
  arguments were passed straight through into an action, so one carrying the separator that
  divides a multi-step action tacked an extra step onto the end — a stray character could type
  text or press a key rather than reporting a mistake. Positions must now be numbers, and a
  request that isn't is refused without running anything.

- **One odd character in a macro name no longer breaks the whole buttons list.** A control
  character — the kind a paste or a copied string can carry invisibly — made the page's reply
  unreadable, so the list showed only "Error loading" with nothing to explain it. Such characters
  are now written in a form the page can read, and accented or emoji names still come through
  exactly as typed.

- **Pointer calibration values the device refuses now say so.** Sending a scale outside the
  accepted range, or something that isn't a number at all, was answered with success while the
  value was quietly dropped — and a request carrying one good axis and one bad one applied half of
  it. Such a request is now refused with the reason, and nothing is applied unless all of it is
  valid. Only affects controlling the device directly; the page already checked before sending.

- **Importing a remote style now rejects button names that only looked valid.** A handful of names
  borrowed from JavaScript's own vocabulary slipped past the import check that promises to name
  every unknown button, and the style then drew a dead key with no label and no action behind it.
  Those names are refused at import now, like any other button the firmware doesn't have.

- **Host names containing punctuation now show correctly on the web page's host bar.** A name with
  a `<` in it lost everything from that character on, and one containing an ampersand escape showed
  the decoded character instead of what you typed — the name was being inserted as markup rather
  than as text. Names are now placed as text, the way every other label on the page already was.

- **Raising the web server's URL length limit no longer breaks the build.** One buffer was sized
  with a fixed number that had to match that limit exactly, so changing it failed to compile with
  an error pointing inside the component rather than at the setting that caused it — and raising
  it is the obvious thing to try, since style uploads are chunked only because a request carries
  around 500 characters of URL. The buffer now takes its size from the setting.

- **The web mouse's scroll arrows no longer keep scrolling after you let go.** Pressing an arrow,
  dragging the cursor off it and releasing left the host scrolling until the page was reloaded,
  because the release was delivered to whatever was under the cursor instead. Holding both arrows
  at once on a touchscreen stranded one of them the same way. Only a mouse or pen could trigger
  the first; a finger never could.

- **A second remote button pressed while the first is held no longer leaves one repeating forever.**
  Holding a d-pad key and then reaching for the volume rocker started a second repeat over the top
  of the first, and letting go cleared only the newer one — the older kept firing at the repeat
  rate until the page was reloaded. The most recently pressed button is now the one that repeats.

- **The web page's larger replies no longer churn the device's memory.** A reply was built up one
  piece at a time, reallocating as it grew, and then copied again in full before being sent — tens
  of kilobytes at once for a settings backup, on memory shared with the Bluetooth stack. Replies
  are now sized up front and handed over without the extra copy. Free memory on a busy device was
  measured dipping to about 23 KB, which is what prompted this.

- **A web request that used the wrong method no longer looks like a crash.** Asking one of the
  device's control endpoints for a page — following it from a browser bar, or a script that reads
  where it should write — was answered with an internal-server error, which reads as firmware that
  fell over. It now answers with an ordinary bad-request error that says what the endpoint expects.

- **Two README entries described things the firmware doesn't accept.** The presence-detection
  section suggested a binary sensor type that isn't in the schema, so copying it gave a config that
  wouldn't validate; the correct type is `paired`. The spare remote buttons were also listed as
  eight when there have been sixteen since v1.8.0.

- **Two README examples couldn't be copied as they stood.** The media button in the main config
  example had a slash in its name, which ESPHome now substitutes for with a warning on every build
  and will refuse outright from 2027.7.0; and the remote-style paste example was abridged with an
  ellipsis, so pasting it into the card gave a JSON error rather than a style. Both carry literal,
  working values now. Thanks to cendern for the first.

## v1.8.0 — 2026-08-12

### Added
- **A paired host's identity key can now be read from Host Actions.** Phones broadcast a random
  address that changes every few minutes, and this key is the only thing that can tie one of those
  back to a known host — what presence detection needs. Take it to Home Assistant or a second ESP32,
  which has to do the detecting, since that job and this component both want to own the Bluetooth
  controller. Shown only when asked for, kept out of backups, and refused to other websites.

- **The web remote can be popped out into a window of its own**, so it stays in reach while you
  scroll the page or work in another app, and pinned back where it was afterwards. The window holds
  the remote and nothing else, sized to it and resized whenever a host switch brings a style of a
  different shape. On a Chromium browser reaching the device over https it can be kept above your
  other windows; elsewhere it opens as an ordinary one.
  The same view can be opened directly at `/ble_keyboard#remote` and bookmarked as a remote-only page.

- **A remote style that draws its own body loses the card from behind it once popped out**, so what
  floats in the window is the shape, shadow and taper it defines rather than a slab inside a slab.
  In the page it keeps its card like the sections around it, and a style that draws no body of its
  own keeps one everywhere.

- **The web remote can now look different on each host.** Pick a style per host slot in the new
  Remote Style panel and the remote re-skins as you switch machines — five shapes alongside the full
  one, from a compact media strip to a full set-top remote with a number pad, colour keys and a
  circular nav ring, in a dark and a light body. Styles are stored on the
  device, so they follow the host rather than the browser. Export one, edit the JSON, and import it
  back to build your own; six fit on the device.

- **More remote buttons, and buttons can carry your own label.** The remote gains Menu, Exit, Guide,
  TV, Voice, Subtitles and a full number pad as real keys, plus sixteen spares that send nothing
  until you give them a per-host override — for app-launcher keys and anything else with no standard
  code worth guessing. A style can now write a button as `["spare1","Netflix"]` to put its own text on the key,
  so an imported layout reads the way the remote it came from does.
- **A remote style can now look like the remote, not just carry its keys.** New circular navigation
  ring and one-piece volume/channel rocker sections, per-button colour and size, inverted light keys,
  and body shaping through gradients, the full border-radius grammar and an optional taper. Enough
  for a style to read as the device it belongs to rather than a generic slab.

- **The Home Assistant remote card draws the same styles as the web page.** Pick one in the card
  editor, or let it follow whatever style the device has for the active host so switching hosts
  re-skins the card too — that needs the new `remote_style` text sensor. A style you made yourself
  can be pasted into the card, where it joins the style list under its own name. The card's layout
  now comes from the firmware's own definitions rather than a second hand-kept copy.

- **Remote keys can now fire Home Assistant actions** — a new action prefix asks HA to run
  one of its own actions over the native API, so a key remapped in Host Actions can drive
  an IR blaster, a script, or a scene, from the HA remote card and the web remote alike.
  Off by default behind a new YAML opt-in, and additionally gated by HA's own per-device
  permission; Host Actions and Macros gain a ready-to-edit preset once enabled.

### Fixed
- **Sharing a device with another Bluetooth component now fails loudly instead of quietly.** Adding
  a tracker or proxy alongside the keyboard used to compile and boot with nothing in the log, then
  starve whichever one lost the race for the radio. The keyboard now checks whether Bluetooth is
  already running, says which component to move to another board, and stops rather than half-working.
- **The web page asks the device for a lot less, so it stops resetting connections.** The position
  finder polled several times a second whatever was on screen; it now stops when its section is
  hidden and slows right down while the map is locked. Any page in the background stops polling
  until it is looked at again, and the browser no longer asks for a favicon the device never had. A
  page and a popped-out remote together now make fewer requests than the page alone used to.
- **Removing a button from the remote no longer moves the others.** The remaining buttons closed the
  gap, so hiding OK pulled the D-pad arrows out of position; a removed button now leaves its place
  empty. A row or section with nothing left visible still collapses.

## v1.7.0 — 2026-08-06

### Added
- **A paste bar on the web keyboard and the keyboard card** — in the web page's keyboard
  header, and on its own line above the card's keys. Paste or type any text and send it as
  one piece instead of tapping it out key by key; multi-line text keeps its line breaks. An
  optional auto mode types text the moment it is pasted, and on HTTPS a clipboard button
  sends the clipboard in one tap. The card can hide the bar via a new editor toggle.
- **Press and hold: a key now stays down on the host for as long as the button is held.**
  Every keypress used to arrive as a short tap however long the button was held, so
  push-to-talk was impossible. Set it per physical key with the new hold and release
  automation actions, or per remote button per host in the new Press and hold panel; the
  Media Remote card needs the new `hold_buttons` sensor. `max_key_hold_ms` guards against
  a release that never arrives.
- **The Media Remote card now follows the per-host hold-to-repeat settings**, via a new
  `repeat_buttons` text sensor. It previously repeated volume and channel only, at a fixed
  speed, ignoring whatever Host Actions said — so a host set to repeat the D-pad did so on
  the web remote but not the card.
- **A text sensor for the connected host's Bluetooth address**, so an automation can act on
  which machine is connected rather than just which slot is active. It reports the host's
  stable identity where one was exchanged at pairing, so it keeps working on phones, whose
  connection address rotates every few minutes. Hosts with a fixed address report that
  address unchanged. The web remote's host buttons and the cards show the same address, so
  a phone no longer appears under one address in the web UI and another in the sensor. Each
  host slot remembers its identity the next time that host connects, so an existing pairing
  starts showing the right address on its own — there is no need to pair it again.
- **A bonded host slot now belongs to its host until you forget it.** A different device that
  pairs while that slot is active is disconnected and its bond removed, instead of quietly
  taking the slot over — which mattered most on Android, where pairing has no PIN and nothing
  stopped the last device to pair from claiming the slot. Your own host is matched by identity,
  so it is still let back in after its address rotates or you re-pair it.
- **A `zoom` option on all three cards**, in the visual editor's Config tab (0.25–3, default
  1). It scales the whole card — buttons, text and spacing together — so you can shrink one
  to fit a smaller space or enlarge it for a wall tablet. The card's height follows the zoom,
  so `zoom: 0.55` brings the full media remote down to about 8 rows, which is as short as
  HA's height slider goes. Everything scales by the same factor in both directions, so the
  buttons keep their shape at any zoom, and a zoomed-in card scrolls rather than squashing.
- **All three Lovelace cards support resizing in sections dashboards.** They keep their
  natural size by default, as before — but the Layout tab now offers sensible width and
  height ranges (1–12 columns, 1–8 rows) instead of warning that the card can't be resized.
  Cards keep their proportions at whatever size you pick and scroll if the card is smaller
  than they are; use `zoom` to change how big the controls actually are.
- **The mouse and keyboard cards scroll as one piece when narrowed.** Previously only the
  title row kept its full width while the keys and the touchpad shrank to whatever was
  visible, so scrolling sideways dragged a squashed keyboard out of view and clipped key
  labels. Every part of the card now shares the same width and scrolls together, at full
  size. To actually make a card smaller rather than scroll it, lower its zoom.

### Fixed
- **The hidden-buttons sensor was empty until the first host switch.** It published before
  the saved lists were read from flash and never again, so a card starting up was told the
  host hid nothing. The new hold and repeat sensors publish on the same path.

### Changed
- **The media remote's buttons stay centred in a 460px column on wide cards**, instead of
  spreading out with the power button stranded at the far edge. Only visible in panel view
  or a wide masonry column; sections cap at 500px, so they look unchanged.
- **Forget Host moved into the Host Actions card**, on the same row as the host picker, and
  it now forgets **the slot the picker shows** rather than always the active host — so a host
  that isn't currently connected can be forgotten too. The host bar at the top is host buttons
  only. Still two taps (`Confirm?`, disarming after three seconds or when you change slot).
  This also puts it on single-slot devices, which never had it: the host bar hides itself
  below two slots, while the Host Actions card is always shown.
- **Both editors' save buttons now read `Save`** — the Macros button was `+ Add` (becoming
  `Save` mid-edit) and the Host Actions one was `+ Set`. The Macros label no longer changes
  to signal add-versus-update; the populated Name and Action fields are the cue instead.
- **The Host Actions replacement box is a 3-line textarea**, matching the Macros action box,
  so a long chained action is readable without scrolling through a single-line field. Both
  action boxes are also wider than the name box beside them, and the two preset dropdowns are
  now a matched width.
- **The host bar fills the card width**, five hosts per row, dividing the space evenly instead
  of leaving a lopsided gap at the right; a short final row stays left-aligned under the one
  above. The toolbar's section toggles likewise stretch to reach the right-hand edge.

## v1.6.0 — 2026-07-27

### Added
- **Hold to repeat on the web remote, configurable per host** — holding a button makes it
  fire repeatedly, the way a real remote ramps the volume or scrolls a menu; a quick tap
  still sends exactly one press. The D-pad, volume, channel, rewind and fast forward
  repeat by default. A **Hold to repeat** panel in the Host Actions card sets which
  buttons repeat, how long a button must be held first (100–2000 ms, default 400) and how
  fast it repeats (50–2000 ms, default 180) — **per host**, since a TV wants a fast volume
  ramp while a PC may want only the D-pad. Stored on the device rather than in the
  browser, so the setting follows the host instead of the phone that set it, and included
  in Backup & Restore. New `/api/ble_keyboard/repeat` and `/repeat_set` endpoints.

  The 50 ms floor on the repeat rate is deliberate: the device drops an identical press
  arriving within 30 ms of the last one, so a faster repeat would silently lose events.

### Fixed
- **Holding a button on the web remote did nothing.** The repeat had been dropped in an
  earlier reinstatement of tap-fires-on-release, leaving the `data-repeat` markup with no
  code behind it while the README still advertised the feature.
- **README** no longer credits the Home Assistant card's Mute button with hold-to-repeat;
  that card repeats volume and channel only.

## v1.5.0 — 2026-07-25

### Added
- **Host switcher on the mouse and remote cards** — the prev/next host selector that
  the keyboard card had is now in all three cards' headers, via the same `host_slots`,
  `host_names` and `active_host_entity` options.
- **Cards stay in sync with each other** — switching the host on one card updates the
  other two, as do switches made from the web control page, a physical button, or a YAML
  action. Works out of the box via the cards' 30-second device poll; adding the optional
  `active_host` sensor makes it instant.
- **Other ESPHome buttons appear on the web control page** — every non-internal `button:`
  in your config is listed automatically, so the page can reach things BLE can't. The
  motivating case is power: a monitor can be slept with `consumer:0x30` but only woken
  with Wake-on-LAN. They work as `press_button:<object_id>` actions too, so they can be
  used in macros, per-host overrides, and the REST API. Keyed by object id rather than
  position, so adding buttons never repoints a saved macro.
- **`hide_buttons` option** to keep destructive buttons (`factory_reset`, `restart`) off
  the page, which has no authentication. Hidden buttons are also refused if their action
  is typed by hand. **`expose_buttons: false`** turns the listing off entirely.
- **`alternate:` action** — runs one **branch** per press instead of everything in sequence,
  so a single button can toggle. Branches split on `||`, while a single `|` keeps meaning
  "next step", so each branch can be a whole sequence — necessary for displays that need a
  confirmation step to power off:

  ```
  alternate:consumer:0x30 | delay:1000 | ok || repeat:3:press_button:samsung_43_m70f_wol
  ```

  Set that as `remote_power` in Host Actions and the remote's power button sleeps the
  monitor over BLE, then wakes it over Wake-on-LAN. Editable with no reflash, and its
  preset **wraps** what's already in the box rather than appending. `repeat:` composes,
  which Wake-on-LAN usually wants since magic packets are unacknowledged UDP. Note this is
  *assumed* state — HID is one-way, so the device can't detect the monitor being switched
  off by other means; the README shows a template-button recipe for when it must be real.
- **`macro:<name>` action** — run a stored web macro from any action string, so macros can
  call each other and an `alternate:` branch can be a whole macro. Names must now be unique
  and cannot contain `|`, since that would split the reference.
- **`show_mac` option** on all three cards to show or hide the active host's MAC address.
- **`host_url` option** on all three cards to point a card at the ESP32 explicitly when
  auto-detection can't find it.

### Fixed
- **The keyboard card's MAC address never displayed.** It looked for the device's URL in
  a `text_sensor.*` entity, but Home Assistant has no such domain — ESPHome text sensors
  become `sensor.*` — so the lookup always failed and the line stayed blank. The cards now
  take the address from the device's `configuration_url` in Home Assistant's device
  registry (or `host_url`), and the MAC is drawn to the left of the selector.
- **Host switching failed for devices with a `-` in their name.** The card built the
  service name from the raw device name instead of the underscored slug.
- **The host poller leaked a timer per dashboard view switch** and never stopped. It is
  now cleared on disconnect, re-armed on reconnect, and runs every 30 s instead of 5 s —
  the endpoint returns every slot at once, so a host switch repaints from cache.
- **The `/api/ble_keyboard/*` endpoints sent `Access-Control-Allow-Origin` twice.** ESPHome's
  `web_server` already adds one globally, and the component added a second, so browsers saw
  `*, *` and refused the request — stricter than sending no CORS header at all. Any
  cross-origin read of the API failed, which is why the cards could never fetch host MACs.
  The component no longer sets the header and relies on ESPHome's.
- **HACS updates could leave stale cards in the browser.** The HACS entry point imported
  the three card files at fixed URLs, so an update re-fetched the entry point (HACS gives
  it a new `?hacstag=`) while the browser could keep serving cached copies of the cards
  themselves. The imports now carry the release version, so every release produces URLs
  no cache has seen.

### Changed
- **Host Actions now reference a macro instead of copying it.** Picking a macro from the
  preset dropdown used to paste a snapshot of its text, so editing the macro afterwards
  left the override running the old version with nothing showing they'd diverged. It now
  inserts `macro:<name>`, which follows the macro. Existing overrides keep their copied
  text and work unchanged — re-pick the macro to convert one into a reference. Overrides
  pointing at a macro that no longer exists are flagged with a ⚠ naming it, updated live
  as macros are renamed or deleted.
- **Your existing buttons will now show on the web control page.** Button listing is on by
  default, so after this update any `restart`, `safe_mode` or `factory_reset` button in
  your config appears on `/ble_keyboard` alongside the keyboard's own. Add them to
  `hide_buttons`, mark them `internal: true`, or set `expose_buttons: false` if you'd
  rather they didn't.

### Notes
- **Reflash required for the MAC display and the button listing.** Both are firmware-side.
  The host switcher itself works after a card update alone; the MAC address and the new
  buttons only appear once the device is reflashed.
- The MAC is read straight from the ESP32 over HTTP. If Home Assistant is served over
  HTTPS the browser blocks that as mixed content and the MAC line hides itself; the
  switcher still works.

**Full changes:** `v1.4.0…v1.5.0`

## v1.4.0 — 2026-07-25

### Added
- **YAML buttons as presets** — your `espidf_ble_keyboard` buttons now appear under a
  **Buttons** group in the web UI's preset dropdowns (Macros *and* Host Actions). Build a
  macro or per-host override by picking an existing button instead of retyping its action.
- **Macros as Host Action presets** — saved macros appear under a **Macros** group in the
  Host Actions preset dropdown, so a per-host override can reuse a macro's actions. (The
  Macros editor's own dropdown intentionally does not list macros.)

### Changed
- Internal refactor of the component for readability and maintainability (no behaviour change).
- Updated the Home Assistant remote card screenshot in the docs.

**Full changes:** `v1.3.0…v1.4.0`
