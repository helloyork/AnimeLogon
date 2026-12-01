# Format 2: component.alc

A format 2 component is a folder:

```text
my-component/
  component.alc     the component: settings, markup, expressions
  assets/           its images: .png .jpg .jpeg .webp .bmp .gif .svg, and Lottie animations: .json
                    and sounds: .wav .mp3 .m4a .aac .flac .wma
  lib/              Lua modules its backend script requires: lib/<name>.lua
```

Pack it into an `.alcomp` (a zip of stored entries) with
`component_check --pack-component my-component my-component.alcomp`, or import the folder
itself: in the AnimeLogon app, import a component and pick its `component.alc`. AnimeLogon reads
everything when it is imported. Images are decoded then, as the signed-in user, into plain bitmaps,
and sounds into plain samples; the lock screen never decodes a file.

Format 1 (`component.xml`, [component-format.md](component-format.md)) keeps working. Use format 2
when a component needs a value computed from data, a list, a choice between layouts, an image or a
shape, freely placed or turned parts, or anything that moves.

## The file

```svelte
<meta format="2" name="Corner clock" author="you"/>

<settings>
  <toggle id="seconds" label="Show seconds" default="false"/>
  <color id="ink" label="Colour" default="#FFFFFF"/>
</settings>

<panel anchor="bottom-left" size="9">
  <shadow blur="0.1" opacity="0.35"/>
  <line>
    <text weight="semibold" figures="tabular" color={settings.ink}>{time.text}</text>
    {#if settings.seconds}
      <text size="0.4" opacity="0.7" space="0.15">{string.format("%02d", time.second)}</text>
    {/if}
    <text size="0.32" hang space="0.2">{time.ampm}</text>
  </line>
  <line gap="0.15"><text size="0.32">{time.date}</text></line>
</panel>
```

`<meta format="2" name="..."/>` comes first; it may also say `author`, `pages`
([Buttons](#buttons)), `category` and `preview` ([In the component library](#in-the-component-library)).
Then, in any order, the sections below, then the markup. Comments are `<!-- ... -->`. The file is
UTF-8, at most 512 KB.

| Section | What it is |
|---|---|
| `<settings>` | What each placement of the component can adjust in the theme editor, besides where its panels are and how large ([Where the person puts it](#where-the-person-puts-it)). |
| `<feed>` | Data the person keeps for the component on the AnimeLogon app's Feed page, which the markup reads as `store.<id>` ([The Feed and the store](#the-feed-and-the-store)). |
| `<network>` | Addresses its backend may reach ([The network](#the-network)). |
| `<keys take="..." action="..."/>` | A key the component takes ([Keys](#keys)). |
| `<channel .../>` | A push channel the component listens on or emits on ([Push channels](#push-channels)). |
| `<sources>` | Data AnimeLogon fetches for it and keeps in its store, without a script ([Declared sources](#declared-sources)). |
| `<reflection .../>` | The component's reflection, which the person may change for each placement ([Reflection](#reflection)). |
| `<script lang="lua" context="service">` | Its backend ([The backend](#the-backend)). |
| `<script lang="lua">` | Its frontend script ([The frontend script](#the-frontend-script)). |
| `<actions allow="..."/>` | The actions its frontend script may ask for with `act` ([Actions from the script](#actions-from-the-script)). |

## Settings

`<settings>` is laid out as the component's page in the theme editor is, so what the file nests is
what the person sees:

| Written | On the component's page |
|---|---|
| straight in `<settings>` | the first card, Look |
| in a `<toggle>` | under that switch, while it is on (or off, with `while="off"`) |
| a `<group>` in `<settings>` | a card of its own, titled by its `label` |
| a ready-made group in `<settings>` | a card of its own; `<animation/>` is the card How it comes in |
| `<properties>` | the Properties card: each group and ready-made group in it is a row that opens to a page |
| (always) | where each panel is and how large ([Where the person puts it](#where-the-person-puts-it)) |

```svelte
<settings>
  <font id="font" label="Font"/>
  <color id="color" label="Colour" default="#FFFFFF"/>
  <toggle id="shade" label="Shade" default="true">
    <number id="strength" label="Strength" default="0.22" min="0" max="1" step="0.01"/>
  </toggle>

  <group id="content" label="Shows">
    <toggle id="date" label="Date" default="true"/>
  </group>

  <animation/>

  <properties>
    <group id="date" label="Date" toggle={Settings.content.date}>
      <color id="color" label="Colour" default={Settings.color}/>
      <number id="size" label="Size" default="0.36" min="0.05" max="2" step="0.01"/>
    </group>
    <shadow blur="0.08" opacity="0.3" y="0.02"/>
  </properties>
</settings>

<panel anchor="top" size="10" extend="animation shadow">
  <backdrop opacity={Settings.shade and Settings.strength or 0}/>
  <line><text font={Settings.font} color={Settings.color}>{Time.text}</text></line>
  {#if Settings.content.date}
    <line><text color={Settings.date.color} size={Settings.date.size}>{Time.date}</text></line>
  {/if}
</panel>
```

| Element | Value in expressions | Attributes |
|---|---|---|
| `<number>` | a number | `min`, `max`, `step`; `unit` and `zero` (below) |
| `<toggle>` | `true` or `false` | the settings shown under it, as children |
| `<choice>` | the chosen `<option value>`; with `from` and none chosen, `nil` | `<option value="..." label="..."/>` children; `from` ([options from the store](#options-from-the-store)) |
| `<color>` | `"#RRGGBB"` or `"#RRGGBBAA"` | |
| `<colors>` | colour stops, as a spectrum's `colors` takes them: `"#8FD3FF 0%, #F3A6FF 100%"` (1 to 8 stops); the page shows a gradient editor | `default` is required |
| `<date>` | `"YYYY-MM-DD"`; the page shows a date picker | `default` is required |
| `<text>` | a string, at most `max` characters (1 to 128) | `max` |
| `<font>` | a font family name, `""` for the default; a font file imported in the app is named by its SHA-256 | |
| `<place>` | a table `{lat, lon, id}` | `default` is required: `"31.23,121.47"` |

A `<number>` may say how the page shows it. `unit="percent"` shows a share from 0 to 1 as a whole
percentage (0.35 as 35 %); `em`, `seconds`, `hz` (whole hertz), `degrees` and `times` follow the
number; `weight` offers a font's named weights (Regular, Semibold...) for a number from 100 to 900;
without one it is a plain number. `zero="none"` has the page say None at 0, for a value that
turns something off there (`<number id="flow" unit="seconds" zero="none"/>`). Neither changes the
value the markup reads.

Every setting has `id` (a lowercase letter, then lowercase letters, digits and `_`, at most 32),
`label`, an optional `detail`, and a `default`. Written out, the default is a value the setting can
take. Written `default={Settings.<id>}` (or `{Settings.<group>.<id>}`), the setting follows that
setting, of the same kind: until the person sets it, it has that setting's value, and putting it back
makes it follow again. So a date's colour can follow the component's colour and still be set apart.
Chains are fine; a loop is refused.

A setting at the top level is read as `Settings.<id>`, and kept for the placement under `<id>`. A
setting in a group is read as `Settings.<group>.<id>` and kept under `<group>.<id>`, so each group may
have its own `color` or `size`. Top-level settings and groups share one set of names; groups hold
settings, not other groups. A group's `id` is never `p` and a number (those name panels).

- A `<toggle>` may hold settings, shown under it while it is on, or while it is off for those written
  `while="off"`. They are read as any setting at their level is; a toggle in a toggle holds nothing.
- `<group id="..." label="...">` holds settings. `toggle={Settings...}` names a switch the group's
  row (or card) carries, which usually also decides in the markup whether the group's part is drawn.
- `<properties>` is written once, straight in `<settings>`. It is a group like the others, the
  Properties card; nothing requires it, but ready-made shadows, reflections and backdrops go in it by
  convention, so every component has them in the same place. `component_check` notes one outside it.

At most 256 settings, those in groups and ready-made groups included, and 32 groups.

A setting belongs to one placement of the component, in one theme. What the component keeps for the
person whichever theme or display it is placed in -- a list of tasks, a home town -- belongs in its
Feed instead ([The Feed and the store](#the-feed-and-the-store)). One id is never both.

### Ready-made groups

A ready-made group is a group whose settings AnimeLogon fixes, so that it knows how to draw with them:
a panel that names one in `extend` is drawn with its values. Each is written as an empty element whose
attributes are the defaults of its settings, written out or following a setting
(`color={Settings.color}`); its `id` is its tag unless it says another, and its `label` the page's
own name for it unless it gives one. Read its values as any group's: `Settings.shadow.opacity`,
`Settings.backdrop.padding_x`.

| Element | Its settings, with their defaults | Drawn on a panel that extends it |
|---|---|---|
| `<animation/>` | `effect` (`fade`, `rise`, `zoom` or `none`; `fade`), `delay` (0 to 5 seconds; 0), `duration` (0 to 3 seconds; 0.4) | How the panel comes in when the lock screen appears: its `enter`, `enter-delay` and `enter-duration`. |
| `<shadow/>` | `opacity` (0.3), `blur` (0.1 em), `x` (0), `y` (0), `color` (`#000000`) | A shadow of all the panel draws, as a `<shadow>` in it. |
| `<reflection/>` | `edge` (`none`, `bottom`, `top`, `left` or `right`; `none`), `opacity` (0.4), `length` (0.6), `gap` (0.05 em), `angle` (0), `blur` (0 em) | The panel mirrored beyond one edge ([Reflection](#reflection)). |
| `<backdrop/>` | `opacity` (0), `shape` (`glow` or `plate`; `glow`), `color` (`#000000`), `radius` (0.35 em), `padding-x` (0.6 em), `padding-y` (0.4 em), `blur` (0 em) | A soft glow or a plate behind the panel, as a `<backdrop>` in it; `blur` frosts what is under a plate. |
| `<texteffects/>` | `outline` (0 to 0.5 em; 0), `outline-color` (`#000000`), `outline-opacity` (1), `glow` (0 to 1 em; 0), `glow-color` (`#FFFFFF`), `glow-opacity` (0.8) | An outline and a glow on every `<text>` of the panel, as its own attributes of those names; a text that writes one keeps its own. |

The ranges are a panel's, a shadow's, a backdrop's and a text's own ([attributes.md](attributes.md)). Without
`<animation/>` a component may write its own group for how it comes in and put the values into the
panel's `enter`, `enter-delay` and `enter-duration`; any ready-made group can be replaced by a group of
the component's own in the same way.

**`extend`** is written on a `<panel>`, as words: the ids of ready-made groups, apart by spaces, each
once, at most 8.

```svelte
<settings>
  <properties>
    <shadow id="near" label="Near shadow" blur="0.04" opacity="0.5"/>
    <shadow id="far" label="Far shadow" blur="0.2" opacity="0.25" y="0.06"/>
  </properties>
</settings>

<panel anchor="bottom" size="8" extend="near far">...</panel>
```

- It names groups by `id`, not by kind: with two shadows, each has an id and the panel names the one
  it wants, or both.
- Shadows add up in the order named, with the panel's own `<shadow>`s first (4 in all). A backdrop or
  a reflection named takes the place of one the panel writes.
- Text effects reach every `<text>` in the panel, in its lines and its buttons alike, but not bars,
  spectra, images or shapes. A text that writes `outline`, `glow` or one of their colours or opacities
  itself keeps what it writes.
- A panel comes in one way: it names at most one `<animation/>`.
- Naming anything else -- a group of the component's own, whose meaning only it knows, or an id with
  no ready-made group -- is refused where it is written. `component_check` notes a ready-made group no
  panel names: AnimeLogon draws nothing with it.

## The Feed and the store

A component's **store** is its own data: one copy for the whole computer, the same on every person's
lock screen and on the start-up screen, kept by AnimeLogon in the component's folder and taken away
with it. The markup reads it as `store.<key>`; whenever it changes, even while the lock screen is up,
the component is drawn again. A store holds numbers, strings, `true` and `false`, lists and tables,
nested at most 16 deep, 1 MB in all.

The `<feed>` section declares what the person fills in on the AnimeLogon app's Feed page: a card for
the component with one control for each module. What they write goes into the store under the
module's `id`. Everyone who uses the computer sees and changes the same values, and they show on the
start-up screen too, so a component decides with `session.state` what it shows before anybody signs
in.

```svelte
<feed>
  <note text="Write today's tasks. More at https://example.com/help."/>
  <list id="tasks" label="Tasks" max="100">
    <text id="title" label="Task" max="200" required="true"/>
    <toggle id="done" label="Done"/>
  </list>
  <choice id="mood" label="Mood">
    <option value="calm" label="Calm"/>
    <option value="busy" label="Busy"/>
  </choice>
</feed>

{#each store.tasks as t}
  <line><text strike={t.done}>{t.title}</text></line>
{/each}
```

| Module | Value in `store.<id>` | Attributes |
|---|---|---|
| `<list>` | a list of tables, one for each item, by its fields' ids | `max` items (1 to 1000, default 100); its fields as children: `<text>`, `<number>`, `<toggle>`, `<choice>`, `<date>`, `<time>`, `<place>` |
| `<text>` | a string | `max` characters (1 to 16384, default 1000), `pattern`, `multiline="true"` for line breaks |
| `<number>` | a number | `min`, `max`, `step` (the values from `min`, or from 0, in steps of it) |
| `<toggle>` | `true` or `false` | |
| `<choice>` | the chosen `<option value>` | `<option value="..." label="..."/>` children |
| `<date>` | `"YYYY-MM-DD"` | `min`, `max` as dates |
| `<time>` | `"HH:MM"`, 00:00 to 23:59 | `min`, `max` as times |
| `<place>` | a table `{lat, lon, name}`, `name` optional | |
| `<status>` | a string the component's backend writes; the page shows it | |
| `<note>` | no value: the author's words on the card; `http://` and `https://` addresses in `text` open in the person's browser | `text` (at most 1000 characters), `label` |
| `<secret>` | none: kept apart from the store, never shown back; the backend sees `secret.<id>` as `true` once filled in ([The network](#the-network)) | `bind` (required): the addresses it may be sent to, an address pattern or `feed.<id>` of a `<host>`; `max` characters (1 to 4096), `pattern` |
| `<host>` | `"scheme://host[:port]"`, the address of the person's own server | `schemes`: `http`, `https` or both (the default), apart by spaces |

Every module but a note has an `id` (as a setting's) and a `label`, and may have a `detail`.
`required="true"` keeps it from being emptied: a list keeps an item, a text a character, a list's
field is in every item. `readonly="true"` (not on a list's fields) means the component fills it in:
the page shows it and does not change it. A `pattern` is a regular expression the whole text must
match, as JavaScript reads it: characters, `.`, `[a-z]` and `[^...]`, `\d \w \s` and their opposites,
`( )`, `(?: )`, `|`, `* + ?` and `{n,m}` (to 100); not back references or look-arounds. At most 32
modules, 16 fields to a list.

The page checks what is typed against these rules, and AnimeLogon checks every write again, whoever
makes it. Not empty is all a value may be when nothing is written yet: the store starts empty, so
`store.tasks` is `nil` until the person adds a task, and the markup falls back
(`{#each store.tasks as t}...{:else}...{/each}`).

Changing the store from the lock screen -- ticking a task there -- takes a backend
([The backend](#the-backend)). `<secret>` and `<host>` go with a backend that reaches the network
([The network](#the-network)); a `<host>` is written by the person alone, never by the backend or a
push channel, and a `<secret>` by nobody but the person on the Feed page. An item may carry fields
its list does not declare; a backend keeps a remote id there, and the page leaves them as they are.

### Options from the store

A placement's `<choice>` may take further options from the store with `from`: `store.<key>` for a
list of words, each an option, or `store.<key>.<field>` for a list of tables, each item's field an
option. The theme editor offers them as the store is when it is opened; with none chosen the setting
is `nil`. This lets one placement show one of several lists the person keeps on the Feed page:

```svelte
<settings>
  <choice id="list" label="List shown" from="store.lists.name"/>
</settings>
<feed>
  <list id="lists" label="Lists">
    <text id="name" label="Name" required="true"/>
  </list>
</feed>
```

## The backend

A component may have a backend: a Lua 5.4 script in `<script lang="lua" context="service">`. It
keeps the component's store up to date and answers what the component's buttons ask of it. Most
components need none; the Feed page and the store are enough to show data. Write one when the lock
screen should change the data -- tick a task, count something -- or when the data is worked out
rather than typed in.

```svelte
<meta format="2" name="Today" author="you"/>

<feed>
  <list id="tasks" label="Tasks" max="100">
    <text id="title" label="Task" max="200" required="true"/>
    <toggle id="done" label="Done"/>
  </list>
</feed>

<script lang="lua" context="service">
  local function count()
    local left = 0
    for _, t in ipairs(store.tasks or {}) do
      if not t.done then left = left + 1 end
    end
    store.left = left
  end

  function service.finish(i)              -- on:press={service.finish(i)} calls this
    local t = store.tasks and store.tasks[i]
    if not t then return nil, "gone" end
    t.done = not t.done
    count()
    return true
  end

  on_change(count)                         -- the Feed page changed the tasks
  count()
</script>

<panel anchor="top-left" size="4">
  {#each store.tasks as t, i}
    <line>
      <button on:press={service.finish(i)} pressed:scale="0.97" pending:opacity="0.5">
        <text strike={t.done}>{t.title}</text>
      </button>
    </line>
  {/each}
</panel>
```

**Where it runs.** One backend runs for each component, however many placements of it the screens
show. It starts when a screen with the component comes up: on a lock screen, in the session of the
person who locked the computer, as that person; on the start-up screen, where nobody is signed in,
as the system. Either way it runs in an isolated process with no access to files, other programs,
the registry or the network of its own (its requests go through AnimeLogon, [The network](#the-network)),
and it never draws anything. It runs only while a lock screen or the
start-up screen is up, never on the desktop, and ends a minute after the screen goes, unless the
screen comes back first. A backend started for one screen is never used for another: when the start-up
screen gives way to a person's lock screen, or the other way round, it ends and another starts. The
start-up screen has a backend too, but it can never reach the network.

**What it may use.** Lua 5.4 with `string` (without `string.dump`), `table`, `math`, `utf8`,
`coroutine`, `os.time`, `os.date` and `os.clock`, `load` of text only, and `require "name"`, which
runs `lib/name.lua` of the component's own folder (names of lowercase letters, digits and `_`). There
is no `io`, no other `os` function, no `debug`, no `package`, and no precompiled Lua anywhere.

| Name | What it is |
|---|---|
| `store`, `private` | The component's store, which the markup reads, and a block of its own nobody else reads or writes ([The Feed and the store](#the-feed-and-the-store)). Plain tables: change them, fields inside them too. When a function of the backend has run, what changed is written key by key, checked as every write is. A key the service does not keep (a value its Feed module does not take, a function, a table holding itself) is put back. |
| `function service.name(args..., caller)` | A function the markup calls. What it returns is the answer; `return nil, "why"` is a failure. `caller` is the placement that called: `{id, theme, display, settings}`. |
| `instances` | The placements on the screens, each `{id, theme, display, settings}`; `settings` as the markup reads them. |
| `on_instances(fn)` | `fn(instances)` when the placements change: a theme changed, a display came or went. |
| `on_change(fn)` | `fn(keys, from)` when the Feed page or a push channel changed the store while the backend runs; `from` is `"feed"` or `"push"`. |
| `on_push`, `channels`, `emit` | Push channels ([Push channels](#push-channels)). |
| `every(seconds, fn)`, `after(seconds, fn)` | `fn` every so many seconds, or once after so many; at least 1 second. |
| `on_stop(fn)` | `fn()` as the backend ends. It has 5 seconds. |
| `signal(name, value, placement)` | A one-time word to the frontend scripts, which hear it with `on_signal` ([The frontend script](#the-frontend-script)): to `placement` (one of `instances`, or its `id`), or to every placement without one. At most 20 a second; use the store for anything that should last. |
| `session` | `state`: `"locked"` or `"startup"`; `user`, the account name of the person who locked the computer. |
| `print(...)` | A line in the backend's log: `%LOCALAPPDATA%\AnimeLogon\backends\<id>.log` for a lock screen, `%ProgramData%\AnimeLogon\logs\backends\<id>.log` for the start-up screen; 256 KB each, then the older half is kept as `.old`. Errors and their place in the script go there too. |
| `json.decode(text)`, `json.encode(value)` | JSON to Lua values and back; `nil` and why when it cannot. `null` reads as `nil`. |
| `fetch(url, options)`, `ws.connect(url, options)` | The network: [The network](#the-network). On the start-up screen always `nil, "offline"`. |
| `secret` | `secret.<id>` is `true` for each `<secret>` the person has filled in, `nil` otherwise; never the value. |
| `xml.decode`, `rss.decode`, `ics.decode` | XML, an RSS or Atom feed, an iCalendar file read into Lua values ([Decoding text](#decoding-text)). |
| `picture(bytes, side)` | An image's bytes made into a picture the markup shows ([Pictures from the network](#pictures-from-the-network)). |

The whole script runs once as the backend starts: set up there, then it waits for calls, timers and
changes. Each of those runs as a coroutine of its own, so one that waits holds nothing else up.

**Calls.** A button calls its backend with `on:press={service.name(...)}`, and the same for
`on:longpress`, `on:wheel-up` and `on:wheel-down` ([Buttons](#buttons)); the arguments are their
values as the component shows them when it is pressed. While the call is out, the button and what it
holds take their `pending:` attributes, as they take `hover:` and `pressed:`. The answer arrives after
what the call changed in the store, so the component already shows the new data when the button lets
go of `pending:`. A call waits up to 3 seconds for a backend that is still starting and 10 seconds for
its answer. It fails with `unavailable` when no backend runs (none is running, it stopped, or the
person's session is not there to run it), with `timeout` when it takes too long, and with `undefined`
when the backend has no such function. The markup reads `service.ready`, `true` while the backend is up.

**Limits and failures.** A backend has 64 MB of memory and a share of the processor. Each run of it --
the script as it starts, a call, a timer -- may take some tens of millions of Lua instructions, about a
fraction of a second; one that takes more is stopped and its call answered `timeout`. An error stops
only the function it happens in: it is logged, and a call it was answering fails with `error`. A
backend that crashes, cannot start, or runs too long three times in a row is not started again until
the component is updated; the component still shows its store meanwhile. Each of those failures is a
line in its log, which the component library shows ([Troubleshooting on a computer](#troubleshooting-on-a-computer)).
Try all of this on the desktop first with `component_dev` ([Developing with component_dev](#developing-with-component_dev)).

`component_check` refuses a script that does not compile, giving its line in `component.alc`, and warns
about functions the markup calls that the script does not seem to define. The import refuses it too.

## The network

A backend may fetch data from the internet or talk to a server in the local network, but only once
somebody has signed in and locked the computer, only to the addresses the component lists in
`<network>`, and only while the setting "Allow components to use the network" is on (it is by
default). The requests leave from a separate AnimeLogon process in the person's session, with their
proxy and VPN; the backend itself has no network. On the start-up screen, before anybody signs in,
`fetch` and `ws.connect` always answer `nil, "offline"`.

```svelte
<network>
  <allow url="https://api.open-meteo.com/v1/*" label="Reads the weather for the places you choose"/>
  <allow url="https://*.example.com/feeds/*" label="Reads the example.com news feeds"/>
  <allow url="http://192.168.1.20:8080/*" label="Your printer's status page"/>
  <allow host="feed.ha" label="Your Home Assistant"/>
</network>
```

**The list.** Each `<allow>` has a `label` that tells the person what the address is for: the install
confirmation lists every address with it, those in the local network apart. At most 32 entries.

- `url="scheme://host[:port][/path]"`: the scheme is `https`, `http` (for `fetch`) or `wss`, `ws` (for
  `ws.connect`), always written. Without a port, the scheme's own (443 or 80); without a path, every
  path. `*` in the path stands for any characters, `/` included. A request matches when its scheme,
  host and port are the entry's and its path matches; its query is not looked at.
- The host may start with `*.`: `*.example.com` covers every subdomain of `example.com` at any depth,
  but not `example.com` itself, which is an entry of its own. What follows `*.` may not be a public
  suffix, a name under which anybody can register one (the [Public Suffix List](https://publicsuffix.org)):
  `*.com`, `*.co.uk`, `*.github.io` and `*.local` are refused. `*` stands only for the whole leftmost
  label: `a*.example.com` and `api.*.example.com` are refused.
- An IP address is written whole (`192.168.1.20`, `[fe80::1]`), never with a wildcard. A machine's
  name (`nas`, `homeassistant.local`) is written whole too.
- Entries with a private, loopback or link-local address, a name of one label, or a name under
  `.local`, `.lan`, `.home.arpa`, `.internal` or `.localhost` are local-network entries. A request to an
  internet entry whose name leads to such an address is refused.
- `host="feed.<id>"` names a `<host>` module of the component's `<feed>`: the address the person
  enters there (`http://192.168.1.10:8123`), with every path, over its scheme and the WebSocket scheme
  beside it (`http` and `ws`, `https` and `wss`). Only the person writes it; a backend's or a push
  channel's write of it is refused. Until it is filled in, it allows nothing.

**fetch(url, options)** sends an HTTP request and waits for the answer, without holding up anything
else the backend does. `options` may give `method` (`GET`, the default, `HEAD`, `POST`, `PUT`,
`PATCH`, `DELETE`, `OPTIONS`), `headers` (a table of names and values), `body` (a string; not for `GET`
or `HEAD`), `timeout` (1 to 8 seconds, the default 8, so that a call waiting on a request is
answered within the 10 seconds a call has) and `binary` (`true`: the body comes back as the bytes it
is, for `picture`). Headers that are AnimeLogon's to send (`Host`,
`Content-Length`, `Connection` and the like) are refused.

It answers `res`: `res.ok` (`true` for a status from 200 to 299), `res.status`, `res.headers` (by
lowercase name), `res.body` (text: bytes that are not UTF-8 read as U+FFFD; with `binary`, the bytes
as they came; at most 4 MB) and
`res.url` (where it ended up). Redirects are followed, at most 5, and each one is checked against the
list as the first address was. A request that gets no answer gives `nil, why, detail`:

| why | When |
|---|---|
| `offline` | the start-up screen, the setting off, or the network process is not there |
| `invalid` | the address or the options are not ones it takes |
| `blocked` | the address, or a redirect, is not on the list, or leads from an internet entry into the local network |
| `secret` | a `{secret.<id>}` that is not filled in, or would go where it may not |
| `busy` | more than 4 requests of the component at once, or 60 in a minute |
| `timeout` | no answer in time |
| `too large` | an answer larger than 4 MB |
| `failed` | the name, the connection, the server's certificate or the server failed |

```lua
local res, why = fetch("https://api.open-meteo.com/v1/forecast?latitude=31.2&longitude=121.5&current=temperature_2m")
if res and res.ok then
  store.temp = json.decode(res.body).current.temperature_2m
else
  print("no weather this time: " .. tostring(why or res.status))  -- the store keeps the last one
end
```

**ws.connect(url, options)** opens a WebSocket (`wss://`, `ws://`; `options` may give `headers` and
`timeout`) and waits until it is open. It answers a connection, or `nil, why, detail`:
`c:send(text)` sends a text message, `c:on_message(fn)` calls `fn(text)` for each text message that
comes (binary ones are not passed on; at most 1 MB a message, 20 a second on average), `c:on_close(fn)`
calls `fn(why)` when the server or the network closes it, and `c:close()` closes it. A backend has at
most 8 open; they all close when it ends.

**Secrets.** A personal token or a private link is a `<secret>` module of the `<feed>`: the person
enters it on the Feed page, which never shows it again, and it is kept apart from the store,
encrypted. Neither the markup nor the backend ever has its value: the backend sees `secret.<id>` as
`true` once it is filled in, and writes `{secret.<id>}` where the value goes -- in the address, a
header or the body of a request, or a message it sends on a socket. AnimeLogon's network process puts
the value in, and only for addresses the secret's `bind` covers and the list allows; anywhere else the
request fails with `secret`. The value is taken out again of whatever comes back: an answer that holds
it reads `{secret.<id>}` instead. A secret's id is never a store key: when a run of the backend sets
`store.<that id>`, nothing it wrote to the store in that run is kept, and its log says why.

```svelte
<feed>
  <secret id="token" label="API token" bind="https://api.todoist.com/*"/>
  <host id="ha" label="Home Assistant address" schemes="http https"/>
  <secret id="ha_token" label="Home Assistant access token" bind="feed.ha"/>
</feed>
<network>
  <allow url="https://api.todoist.com/*" label="Reads and closes your Todoist tasks"/>
  <allow host="feed.ha" label="Your Home Assistant"/>
</network>
<script lang="lua" context="service">
  if secret.token then
    local res = fetch("https://api.todoist.com/rest/v2/tasks", { headers = { Authorization = "Bearer {secret.token}" } })
  end
</script>
```

All of this is checked when the component is imported and by `component_check`: the list's rules,
the public suffixes, that every `host` and `bind` names a `<host>` module, and that a component with
secrets has a list. The backend's log gets a line for every request (the address as the script wrote
it, with `{secret.<id>}`, never a value), what it answered and how long it took.

## Declared sources

Most data from the internet needs no script: declare where it comes from in `<sources>`, and
AnimeLogon fetches it while a person's lock screen is up and keeps it in the store. The requests go
the way a backend's `fetch` goes: to addresses on the `<network>` list, with secrets put in only where
they are bound, and never on the start-up screen, which shows what was fetched last.

```svelte
<meta format="2" name="Weather" author="you"/>

<settings>
  <place id="where" label="Place" default="31.23,121.47"/>
</settings>

<network>
  <allow url="https://api.open-meteo.com/v1/*" label="Reads the weather for the places you choose"/>
</network>

<sources>
  <http id="wx" every="30m"
        url="https://api.open-meteo.com/v1/forecast?latitude={settings.where.lat}&amp;longitude={settings.where.lon}&amp;current=temperature_2m">
    <number id="temp" json="current.temperature_2m"/>
  </http>
</sources>

<panel anchor="top-right" size="4">
  <text>{store.wx and store.wx.temp and math.floor(store.wx.temp + 0.5) .. "°" or "--°"}</text>
</panel>
```

| Source | What it keeps in `store.<id>` |
|---|---|
| `<http id url every>` | JSON. Each `<number>`, `<text>`, `<toggle>` or `<value>` child has an `id` and a `json` path into the answer, as JavaScript writes it (`current.temperature_2m`, `daily.time[0]`, items counted from 0), and keeps what it finds there under its `id`: a number (text that reads as one too), text (at most `max` characters, 1000 by default), `true` or `false`, or any value (a list cut to `max` items, 100 by default). At least one; at most 32. `<header name value>` children send headers (at most 8). |
| `<rss id url every max>` | A feed: `title`, `link`, and `items`, at most `max` (20; at most 100), each `{title, link, date, summary, image}`, as `rss.decode` gives them with summaries cut to 300 characters. |
| `<calendar id url every days max>` | An iCalendar file: `name`, and `events` from today's midnight for `days` days (7; at most 62), at most `max` (50; at most 200), each `{summary, location, start, finish, all_day}`, recurring events expanded. |
| `<image-url id url every size>` | A picture: `picture` (for an `<image>`'s `src`), `width`, `height`; at most `size` pixels on its longer side (512; 16 to 1024). |

Each also keeps `updated`, when it last succeeded (`os.time()` seconds), `checked`, when it was last
tried, and while the last try failed, `error`, why. A failure leaves the rest as it was: the lock
screen goes on showing the last values. `every` is how often to fetch: a whole number and `s`, `m`,
`h` or `d`, from `5m` to `7d`, `30m` when it is not given. It counts across lock screens: a source
tried ten minutes ago is not fetched again when the screen comes up, and a failed one is tried again
after two minutes.

**Addresses.** `url` is an address on the `<network>` list, with its scheme and host written out. After
the host it may take values, put in when it is fetched:

- `{settings.<id>}`, `{settings.<id>.<field>}`: the placement's setting; a place as `.lat`, `.lon` or
  `.id`. A source that names a setting is fetched once for each different value among the placements
  on the screens, and each placement reads its own as `store.<id>` (two placements showing two cities
  read two temperatures from the same `store.wx`). A backend sees them as `store.<id>[<key>]`, one
  entry for each value; at most 16 are kept.
- `{feed.<id>}`, `{feed.<id>.<field>}`: the value of a Feed module (a text, number, toggle, choice,
  date or time; a place as `.lat`, `.lon` or `.name`). When the person changes it, the source is
  fetched again at once.
- `{secret.<id>}`: a `<secret>` module, put in by AnimeLogon's network process only where its `bind`
  allows. A private calendar link that is itself the secret is written `url="{secret.<id>}"`.

Values are percent-encoded in an address and go into a header's value as they are. A `<host>`
module's address may start the url: `url="{feed.ha}/api/states/sun.sun"`, with
`<allow host="feed.ha"/>` on the list. `component_check` and the import refuse a source whose address
is not on the list, that names a setting or module the component does not have, or whose `json` path
or `every` is not one, and a source `id` that is also a Feed module or a channel's `into`.

A component may have a backend script and sources together: one backend runs both, the sources
first. A component with sources alone shows no "Background script" on the install confirmation; its
addresses are listed as any backend's are.

## Decoding text

The backend and the frontend script read fetched text with these, besides `json.decode`. Each gives
`nil` and why for text it cannot read, never guesses, and reads at most 8 MB. None reads a DTD,
expands an entity of its own, or fetches anything.

| Function | Gives |
|---|---|
| `xml.decode(text)` | The root element: `{name, attr = {name = value}, text, children = {elements...}}`. `text` is the element's own character data (CDATA included), `""` when it is only white space. Names keep their prefixes (`media:thumbnail`). UTF-8, or ISO 8859-1 and Windows-1252 when the document says so. At most 100000 elements, 64 deep. |
| `rss.decode(text, {max})` | An RSS 0.9x, 1.0 or 2.0 feed, or an Atom feed: `{title, link, description, updated, items}`, each item `{title, link, id, date, summary, image}`, at most `max` (100; at most 1000) in the feed's order. Dates are `os.time()` seconds; titles and summaries are plain text, HTML taken out; `image` is the address of an enclosure, a thumbnail or the like. |
| `ics.decode(text, {from, to, max})` | An iCalendar file: `{name, events}`, each event `{summary, location, description, uid, start, finish, all_day, recurring}` sorted by `start`. With `from` and `to` (`os.time()` seconds, at most a year apart) it gives each occurrence inside that window: recurring events expanded (`FREQ` from `DAILY` to `YEARLY`, with `INTERVAL`, `COUNT`, `UNTIL`, `BYDAY`, `BYMONTHDAY`, `BYMONTH`, `WKST`), with `RDATE` and `EXDATE`, and with changed and cancelled occurrences, at most `max` (200; at most 2000). Without them, each event once, as written. Times in a time zone the file defines are read in it; an all-day event starts at this computer's midnight of its day. A rule with other parts gives its first occurrence alone. |

```lua
local res = fetch("https://example.com/news.xml")
if res and res.ok then
  local feed, why = rss.decode(res.body, { max = 5 })
  if feed then store.headlines = feed.items else print("no feed: " .. why) end
end
```

## Pictures from the network

A backend turns an image it fetched into a picture the markup shows. `picture(bytes, side)` decodes
the bytes in the backend's own isolated process, as an imported image is decoded (PNG, JPEG, WebP,
BMP, GIF's first frame; at most 24 million pixels before it is made smaller), and gives a value the
store keeps, its width and height; or `nil` and why. `side` is the most pixels on the longer side,
512 by default, from 16 to 1024. Fetch the bytes with `binary = true`:

```lua
local res = fetch("https://example.com/cover.jpg", { binary = true })
if res and res.ok then
  store.cover = picture(res.body, 256)   -- the store keeps the last one if this fails
end
```

```svelte
{#if store.cover}
  <image src={store.cover} size="2" width="2" fit="cover" radius="0.2"/>
{/if}
```

Only the picture's pixels leave the backend; AnimeLogon keeps them beside the component's store, for
every person's lock screen and the start-up screen, so the last picture shows there too. A component
keeps at most 64 pictures, 16 million pixels in all; one the store no longer names is let go after two
minutes. A run of the backend makes at most 24. An `<image-url>` source does all of this without a
script.

## Push channels

A push channel lets a program in a signed-in person's session -- a sync script, another app's
plug-in, a scheduled task -- hand data to components, and hear back what happened on the lock
screen. A channel is a name shared by every component that declares it: a lowercase letter, then
lowercase letters, digits, `.`, `-` and `_`, at most 64 characters. Plain names such as `todo`,
`todo.done`, `events` and `counter` let tools and components from different authors find each other.

```svelte
<channel listen="todo" into="tasks" label="Tasks a sync tool on this computer pushes"/>
<channel emit="todo.done" label="A task pressed on the lock screen"/>
```

- `listen` with `into`: what is pushed on the channel goes straight into `store.<into>`, checked as
  every write to the store is. Where `into` is a Feed module, only values the module takes are
  kept; mark the module `readonly="true"` when the channel alone fills it. No script is needed.
- `listen` without `into`: only the component's backend sees what is pushed (`on_push`).
- `emit`: the component's backend sends events on the channel (`emit`).
- `label` says what the channel carries. The confirmation before the component is installed lists
  the channels.

A component declares at most 16 channels, listens on a name once and emits on it once. `into` is never
a setting's id, two channels never go into one key, and `emit`, or `listen` without `into`, needs a
backend script.

### Pushing

```text
animelogon.exe push <channel> <file.json | ->
```

Reads JSON (UTF-8, at most 1 MB; from standard input with `-`) and gives it to every installed
component that listens on the channel. An array is a list and an object a table; `null` alone removes
the key; `null` inside, and arrays and objects nested more than 15 deep, are refused, as is anything
the store does not take (strings over 64 KB, keys over 128 characters, more than 10000 items). One
person may push on one channel 10 times at once, then once a second.

| Exit code | Meaning |
|---|---|
| `0` | Every component listening on the channel took it. |
| `1` | The AnimeLogon service could not be reached (AnimeLogon is not installed or not running). |
| `2` | The command line is not as `push` takes it. |
| `3` | The file could not be read, or is not JSON that can be pushed. |
| `4` | No installed component listens on the channel. |
| `5` | Every component listening refused it: it does not match what they take. Each reason is written to standard error. |
| `6` | Some components took it and others refused it. |
| `7` | Too many pushes on the channel; try again in a few seconds. |

### Listening

```text
animelogon.exe listen <channel> [--once]
```

Prints each event components emit on the channel as one line of JSON on standard output, in ASCII
(other characters as `\u` escapes). Events wait for a listener: those emitted while nothing listens
are printed, oldest first, when `listen` next runs. Each event is printed by one listener, and only to
the person on whose lock screen it happened; an event from the start-up screen goes to anybody's.
AnimeLogon keeps at most 256 events for a person, 16 KB each, and drops the oldest first. An event is
taken away once it has been printed: one that could not be written stays for the next listener.

With `--once`, `listen` exits with `0` after the first event. Otherwise it runs until it is ended; when
the service goes away (an update), it connects again for a minute and then exits with `1`. It exits
with `1` too when the service cannot be reached at all, and with `2` for a command line it does not
take.

`animelogon.exe` is a Windows program, not a console program. PowerShell waits for it, and sets
`$LASTEXITCODE`, when its output is piped:

```powershell
$animelogon = "$env:ProgramFiles\AnimeLogon\animelogon.exe"
& $animelogon push todo tasks.json | Out-Host
& $animelogon listen todo.done | ForEach-Object { $_ | ConvertFrom-Json }
```

In a batch file `cmd` waits for it; at a `cmd` prompt, use `start /wait`. Programs that start it with
their own pipes, such as Node.js `child_process` or Python `subprocess`, need nothing more.
[`examples/format2-pushed-todo`](../examples/format2-pushed-todo) has a PowerShell script that pushes
the tasks of a Markdown file and ticks those pressed on the lock screen.

### In the backend

| Name | What it is |
|---|---|
| `on_push("name", fn)` | `fn(value, name)` for each value pushed on a channel the component listens on, while the backend runs. A push that goes `into` the store reaches `on_change(keys, "push")` first. |
| `channels` | The last value pushed on each channel the component listens on, by name (`channels.todo`, `channels["todo.done"]`): on a lock screen, what that person pushed since the computer started; on the start-up screen, the last anybody pushed. |
| `emit("name", value)` | Sends an event on a channel the component emits on; `value` is data, or nothing. Events go out after what the same function wrote to the store, at most 16 from one run. |

### What any program can do

Any program running in a signed-in person's session can push on any channel and listen to any
channel; a component shows on the lock screen whatever is pushed to it. AnimeLogon checks every value
against the component's rules and limits, and a push reaches only the store key the component names,
never its backend's private block. A program cannot use a push to take keys or passwords: the lock
screen gives components at most one key press each time it comes up ([Keys](#keys)).
## The frontend script

A component may also have a frontend script: Lua 5.4 in `<script lang="lua">`, without `context`. It
holds the state of the component's interface -- which page it shows, whether a part is open, a
little game -- and the markup reads its globals by their bare names, as Svelte reads a component's
variables. Very few components need one: `<meta pages>`, the actions buttons name, the store and the
backend do most things. Write one when what the interface does next depends on more than one button
can say.

```svelte
<meta format="2" name="Notes" author="you"/>

<script lang="lua">
  page = 1                      -- the markup reads page, open and count by name
  keep "page"                   -- the page it was on comes back at the next lock screen
  open = false
  count = #(store.notes or {})

  function turn(by)             -- on:press={turn(1)} runs this
    page = (page - 1 + by) % math.max(count, 1) + 1
  end

  on_key("space", function() open = not open end)
  on_data(function(what) count = #(store.notes or {}) end)
</script>

<panel anchor="top-right" size="4">
  <line>
    <button on:press={turn(-1)}><text>‹</text></button>
    <text>{page} / {count}</text>
    <button on:press={turn(1)}><text>›</text></button>
  </line>
  {#if open}<line transition:fade><text>{store.notes and store.notes[page]}</text></line>{/if}
</panel>
```

**Where it runs.** Each placement's script runs in a Lua state of its own; the placements of one
component on the screen share one isolated process, beside the lock screen, with no access to files,
other programs, the registry or the network. It starts as a screen with the component comes up --
the start-up screen and a lock screen alike -- and ends as it goes. The markup is drawn at once,
before the script has said anything: until it does, its variables read as `nil`, except those it
kept last time, which read as kept. Write the markup so that `nil` draws something sensible.

**What the markup reads.** Its globals, as they are at the end of each run of the script: the
script's first run, a handler finishing, or a handler waiting for the backend. Only the names the
markup reads are sent, and only when they changed. A local (`local page = 1`) is invisible to the
markup. A global is a number, a string, `true` or `false`, or a table that is a list or a record;
anything else (a function, a table holding itself) reads as `nil`, and the script's log says so. The
markup's own names come first in what it reads, so a script may not set a global named after them --
`store`, `settings`, `session`, `time`, `battery` and the rest of the data -- and the import refuses
one that does.

**What it may use.** The same Lua as the backend ([The backend](#the-backend)), `require` of its own
`lib/` included, and:

| Name | What it is |
|---|---|
| its globals | What the markup reads, by name. |
| `keep "name"` | The global `name` is kept for the next lock screen: set at once to what it was when the screen last went, if anything was kept, and its value returned. At most 16 names, and 16 KB, for a placement. Kept for each placement (its theme and its place in it), on this computer only; a placement copied into another theme starts afresh. |
| `store`, `settings`, `data`, `session` | Read-only: the component's store; this placement's settings; `data.battery`, `.power`, `.media`, `.system`, `.network`, `.keyboard`, `.wallpaper` and `.user`, each the same table the markup reads under that name; `session.state` and `session.user`. Writing to them is an error: the store changes through the backend. `data` holds only the parts the script names as `data.<part>` (all of them when it uses `data` any other way). There is no `data.time`: use `os.date`. |
| `service.name(args...)` | Calls the backend and waits for the answer: what the backend returns, or `nil, "why"` (`unavailable`, `timeout`, `undefined`, `error`, or the backend's own reason). What the call changed in the store is there before the answer. Called from a handler or the script's first run, not from a coroutine of the script's own. `service.ready` is `true` while the backend is up. |
| `act("name"[, n])` | Asks for an action, any a button may name ([Buttons](#buttons)); with `n` it is `name:n`, signed where the action is a step or a seek: `act("system.volume.set", 40)`, `act("media.seek", -10)`. Only the actions the component's `<actions>` allows are carried out ([Actions from the script](#actions-from-the-script)); at most 10 a second. |
| `on_key("key", fn)` | `fn(key)` when the key is pressed and goes to this component: one key press in all each time the screen comes up, as with `<keys>` ([Keys](#keys)). The key is written out, as `<keys take>` names it. |
| `on_signal("name", fn)` | `fn(value)` when the backend says `signal("name", value)`. |
| `on_data(fn)` | `fn(what)` when the store (`"store"`) or the data the script reads (`"data"`) changed. |
| `on_session(fn)` | `fn(session)` when who is at the screen changed. |
| `every(seconds, fn)`, `after(seconds, fn)` | As the backend's: at least 1 second. The script never runs once a frame; for motion, use `tween`, `spring`, `<animate>` and transitions in the markup. |
| `json`, `xml`, `rss`, `ics` | The backend's decoders ([Decoding text](#decoding-text)), for text the store holds. |
| `print(...)` | A line in `%ProgramData%\AnimeLogon\logs\frontends\<id>.log`. |

**From the markup.** `on:press={name(args...)}` on a button runs the script's global function `name`
with the arguments as the component shows them, and the same for `on:longpress`, `on:wheel-up` and
`on:wheel-down` ([Buttons](#buttons)). A `<slider bind:value={name}/>` on one of the script's
variables sets it from 0 to 1 as it is dragged; the slider follows at once ([Sliders](#sliders)).

### Actions from the script

A frontend script does what a button does only with the actions the component declares at the top of
the file, in `<actions allow="..."/>`: each action as a button names it, without its number, apart by
spaces. The script may ask for those however it works out the name, and for nothing else; an `act` of
any other is not done, and its log says so. The AnimeLogon app lists what they do (the volume, the
brightness, media control) before the component is installed, as it does for buttons.

```svelte
<actions allow="system.volume.set media.seek component.page.set"/>

<script lang="lua">
  function quieter() act("system.volume.set", 20) end
  function back(seconds) act("media.seek", -seconds) end
  function open(page) act("component.page.set", page) end
</script>
```

`allow` is written out, once, and needs a frontend script. Each word is an action a button may name,
with what follows `:` left out: `system.volume.set` covers `act("system.volume.set", 40)`,
`system.volume.step` covers steps up and down, `wake` and `media.toggle` stand as they are.
`component_check` warns about an `act("...")` the script writes out that `<actions>` does not allow.

**Limits and failures.** Each placement's script has 16 MB of memory; each run of it a few million Lua
instructions, a few hundredths of a second; one that takes more is stopped. An error stops only the
function it happens in, and is logged. A frontend that crashes, cannot start, or runs too long three
times in a row is not started again until the component is updated; its markup still shows, with what
it kept. When the AnimeLogon app switches pressing off, the scripts still run but nothing is pressed,
no key is taken and `act` does nothing.

`component_check` refuses a script that does not compile and warns about variables the markup reads
that the script does not seem to set, or declares local.

## Markup

Panels sit at the top. A panel holds lines, shadows, a backdrop, and inline elements; inline
elements written straight in a panel, one after another, share one line. A line holds inline
elements. Words go only inside `<text>`.

| Element | Holds | Attributes |
|---|---|---|
| `<panel>` | lines, inline elements, `<shadow>`, `<backdrop>`, `<animate>` | as format 1's panel: `anchor`, `size`, `margin`, `offset-x`, `offset-y`, `align`, `opacity`, `enter`, `enter-delay`, `enter-duration`; and `layout`, `width`, `height`, `blend`, `resize`, `label` |
| `<line>` | inline elements, `<animate>` | `gap`, `opacity`, and the [placing](#turning-and-placing) attributes |
| `<text>` | words and `{expressions}`, `<animate>` | as format 1's text; and `strike`, `lines`, `overflow`, `scroll-speed`, `outline`, `outline-color`, `outline-opacity`, `glow`, `glow-color`, `glow-opacity` |
| `<bar>` | `<animate>` | `value`, a number from 0 to 1 (required); as format 1's bar otherwise |
| `<spectrum>` | | as format 1's spectrum |
| `<image>` | `<animate>` | `src` (required), `size`, `width`, `radius`, `opacity`, `space`, `fit`, `mask`, `segment`, `loop`: see [Animated images](#animated-images) |
| `<shape>` | `<animate>` | `kind`, `width`, `height`, `color`, `opacity`, `stroke`, `stroke-width`, `stroke-opacity`, `radius`, `start`, `sweep`, `thickness`, `space`, `d`, `viewbox`, `dash`, `colors`, `angle` |
| `<chart/>` | | `values` (required), `kind`, `width`, `height`, `min`, `max`, `count`, `color`, `opacity`, `colors`, `angle`, `stroke-width`, `fill-opacity`, `gap`, `radius`, `smooth`, `dash`, `space`: see [Charts](#charts) |
| `<shadow/>` | | as format 1's |
| `<backdrop/>` | | as format 1's, and `blur` |
| `<animate/>` | | `attribute`, `values` or `from` and `to`, `duration`, `delay`, `repeat`, `direction`, `easing`: see [Motion](#motion) |
| `<button>` | inline elements | `action`, `longpress`, `wheel-up`, `wheel-down`; in a free panel the [placing](#turning-and-placing) attributes: see [Buttons](#buttons) |
| `<slider/>` | | `bind:value` (required), `length`, `thickness`, `radius`, `color`, `opacity`, `track`, `track-opacity`, `space`, `thumb`, `step`, and the [placing](#turning-and-placing) attributes: see [Sliders](#sliders) |

Inline elements (`<text>`, `<bar>`, `<spectrum>`, `<image>`, `<shape>`, `<chart>`) and lines also take the
placing attributes `rotate`, `scale`, `dx`, `dy`, `origin`, `x` and `y`.

Format 1's attributes keep their values, defaults and ranges ([attributes.md](attributes.md)), but
format 2 has no `label`, `when`, `show` or `until`, and `<text>` has no `value`: the words are its
contents, and blocks decide what is shown.

**Images.** `src` names a file under `assets/`: `assets/sun.svg`, `assets/icons/rain.png`. Names are
letters, digits, `.`, `_` and `-`, joined by `/`. `size` is its height in em (1 by default); it is
as wide as its proportions make it, unless `width` says otherwise. `fit` says how it fills that
box: `contain` (the default: all of it, as large as fits), `cover` (the whole box, cut at the
sides) or `fill` (stretched). `radius` rounds its corners (em); `mask="ellipse"` cuts it to the
ellipse inside the box instead, so a square box with `fit="cover" mask="ellipse"` gives a round
cover picture. An SVG is drawn at 512 pixels on its longer side; any image is kept at 2048 at most.

`src` may also be a picture from [data](#data): `src={media.cover}`, the cover of what plays, and
`src={user.picture}`, the account picture of the person who locked the computer. Each is at most 512
pixels on its longer side and takes `fit`, `mask` and `radius` as an asset does. While there is no
such picture the value is `nil`, as any data without a value is, and the image draws nothing: give it
a fallback with `{#if media.cover}` or `src={media.cover or "assets/note.svg"}`. Both come from the
person's own session, so they are there only on their own lock screen: never on the start-up screen,
and the cover only while something plays and its app gives one. A picture from data is a value, not
a path, so it is never written out in the markup. A picture the component's backend or an
`<image-url>` source made is a value of its store, `src={store.cover}`, shown on every screen
([Pictures from the network](#pictures-from-the-network)).

```svelte
{#if media.cover}
  <image src={media.cover} size="2" width="2" fit="cover" mask="ellipse"/>
{:else}
  <shape kind="ellipse" width="2" height="2" opacity="0.15"/>
{/if}
<image src={user.picture} size="1.4" width="1.4" fit="cover" radius="0.25"/>
```

An animated GIF, APNG or WebP, or a Lottie animation (`.json`), plays: see
[Animated images](#animated-images).

**Shapes.** `kind` is `rect` (the default), `ellipse`, `ring`, `arc`, `line` or `path`, drawn in a
box `width` em wide and `height` em tall. `color` and `opacity` fill it, or `colors` (stops, as a
spectrum's: `"#FF0080 0%, #00C0FF 100%"`) fill it with a gradient along `angle` degrees (0 up, 90,
the default, to the right). `stroke`, `stroke-width` (em) and `stroke-opacity` outline a rectangle,
an ellipse or a path; `dash` (em, `"0.2 0.1"`: dash, gap, ...) breaks the outline, or a ring's or an
arc's line, into dashes. A `ring` or an `arc` runs from `start` degrees (0 at the top, clockwise)
through `sweep` (360 is all the way round), `thickness` em wide; a ring also draws its whole track
in `stroke` at `stroke-opacity`. A `line` is a bar `height` em thick.

A `path` draws `d`, SVG path data (`M L H V C S Q T A Z`, absolute and relative), fitted inside its
box with its proportions kept: from `viewbox` (`"0 0 24 24"`) when given, else from the path's own
bounds.

```svelte
<shape kind="path" width="1" height="1" viewbox="0 0 24 24" color="#FFD000"
       d="M12 2 L15 9 L22 9 L16.5 13.5 L18.5 21 L12 16.5 L5.5 21 L7.5 13.5 L2 9 L9 9 Z"/>
```

Images, shapes, charts and bars sit on the line centred on its words.

### Animated images

An animated GIF, APNG or WebP, or a Lottie animation, plays round and round on the lock screen.
Each is turned into frames when the component is imported, at most 256 of them, made smaller if
all of them together would pass 24 million pixels. GIF, APNG and WebP frames are drawn as a browser
draws them, each for as long as the file says (a frame of 10 ms or less shows for 100 ms). WebP
needs Windows' WebP Image Extension, as a still WebP does.

A Lottie animation is a `.json` file as Bodymovin, LottieFiles and other tools export it, without
expressions, text layers or images outside the file (embed them as PNG or JPEG). `.lottie` files are
not read: export plain JSON. It is drawn at its own frame rate, at most 60 frames a second (30 when
that keeps it sharper, fewer for one longer than 256 frames allow, down to 10 a second; what does not
fit is left out), and as large as the component draws it on a 4K display, half again for a panel
the person makes larger: an `<image size="1">` in a panel of `size="4"` is drawn 130 pixels tall.
Its markers become parts the `<image>` can play by name.

`segment` chooses the part that plays:

| Value | Plays |
|---|---|
| none, or `""` | all of it, round and round with the lock screen's clock |
| a name: `"playing"` | the Lottie marker of that name (a name it does not have plays all of it) |
| frames: `"12-30"`, `"4"` | those frames, counted from 0 as the file has them; one number is one frame, still |
| seconds: `"0.5s-1.25s"`, `"2s"` | the frames showing from the first time to the second; one time is the frame showing then |

A value that reads as frames or seconds is never a name. For a Lottie animation, count in seconds
or name its markers: its frames are the ones drawn at import, not the ones in the file.

`loop="false"` plays the part once and holds its last frame. A part starts from its first frame when
the image appears, and again whenever `segment` (or `loop`) gives another value, so one image can
show states:

```svelte
<image src="assets/equalizer.json" size="1.2"
       segment={media.state == "playing" and "playing" or "paused"}/>
<image src="assets/bell.json" segment={time.minute == 0 and "ring" or "rest"} loop="false"/>
```

Previews in the AnimeLogon app show an animated image still, at the frame of its part that covers
the most of its box.

### Charts

A `<chart/>` draws a list of numbers in a box `width` em wide (4 by default) and `height` em tall
(1): `kind="line"` (the default) through them, `kind="area"` with the room under the line filled,
or `kind="bar"`, a bar each. `values` is a list from an expression (`values={system.cpu_history}`)
or numbers written out (`values="3 1 4 1 5"`); anything in the list that is not a number, or a `-`
written out, breaks a line there. At most 512 values are drawn, the newest.

The chart runs from `min` at the bottom to `max` at the top; either left out is the values' own
smallest or largest. Bars and areas stand on the bottom, or on zero when the range runs from below
zero to above it. `count` gives the chart that many places, the values standing at the right, so a
history that is still filling grows in from the right instead of stretching.

`color` and `opacity` draw it, or `colors` and `angle` with a gradient across its box, as a shape's.
A line is `stroke-width` em wide (0.06; 0 draws no line, only an area's fill), with round ends and
joins, `dash` breaking it into dashes; `smooth="true"` curves it through the values. An area is filled
at `fill-opacity` (0.3) of the chart's opacity. A bar leaves `gap` of its place empty (0.2, a share
from 0 to 0.95), its corners rounded by `radius` em.

```svelte
<chart kind="area" values={system.cpu_history} min="0" max="1" count="60" width="5" smooth="true"/>
```

**Words.** Besides format 1's attributes, a `<text>` may be struck through (`strike`). With `max`
(em) and `lines` (1 to 20) its words wrap onto that many lines at most, the last cut short with an
ellipsis; the line after it is set from its last line. With `max` and `overflow="scroll"`, words
wider than `max` scroll round in that room at `scroll-speed` em a second (2 by default), pausing
where they begin. `outline` (em) draws an outline outside the letters in `outline-color` (black by
default) at `outline-opacity`; `glow` (em) a soft glow around them in `glow-color` (white) at
`glow-opacity` (0.8).

## Turning and placing

`rotate` (degrees, clockwise), `scale` and `dx`, `dy` (em) draw an element or a whole line moved and
turned without moving anything else. It is moved first, then scaled and turned about its `origin`
as it was laid out: one of `top-left`, `top`, `top-right`, `left`, `center` (the default), `right`,
`bottom-left`, `bottom`, `bottom-right`, a point of its box. So `dy="-1.6" rotate="30"` puts a dial's
tick 1.6 em out from its origin, 30 degrees round, and `origin="bottom" rotate={time.minute * 6}`
turns a minute hand about its foot.

A panel with `layout="free"` does not set its lines one under another: each line, and each inline
element written straight in the panel, goes where its `x` and `y` (em from the panel's top left)
say, its `origin` on that point, and they may overlap. The panel's box is `width` by `height` em from
its top left, or with either missing what its parts cover; `anchor`, `margin` and the offsets place
that box. Parts outside the box are drawn all the same.

```svelte
<panel anchor="top-right" size="5" layout="free" width="4" height="4">
  {#each {0, 30, 60, 90, 120, 150, 180, 210, 240, 270, 300, 330} as a}
    <shape x="2" y="2" width="0.08" height="0.3" dy="-1.6" rotate={a}/>
  {/each}
  <shape x="2" y="2" origin="bottom" width="0.12" height="1.1" rotate={time.hour % 12 * 30 + time.minute / 2}/>
  <shape x="2" y="2" origin="bottom" width="0.07" height="1.6" rotate={time.minute * 6}/>
</panel>
```

## Where the person puts it

Whatever the settings offer, the person can move each panel on the theme page and set its
`anchor`, `offset-x`, `offset-y`, `margin` and `size` there, as for a format 1 panel; what they set
wins over what the markup writes, an expression included. The page names the panels in the order
they are written, those in blocks too (a panel an `{#each}` repeats is moved as one), by their
`label` where there is more than one: words, not an expression. What they set is kept by that order,
so when revising a component people already use, add new panels after the existing ones.

`resize` says how the person may resize a panel, as a word:

| `resize` | On the theme page |
|---|---|
| `scale` (the default) | the corners scale the whole panel, its shape kept |
| `none` | it moves but keeps the size the markup gives it |
| `free` | as `scale`, and the sides change its `width` and `height` apart; only with `layout="free"` |

A free panel that lets its box change places what it holds by the box rather than stretching it:
anything inside a panel reads the panel's box, in em, as `panel.width` and `panel.height` (0 where
the panel is as large as what it holds), so `x={panel.width - 0.5}` keeps a part half an em from the
right edge however wide the person makes it.

```svelte
<panel anchor="bottom" size="4" layout="free" width="8" height="1" resize="free">
  <backdrop shape="plate" opacity="0.3" padding-x="0" padding-y="0"/>
  <shape x={panel.width / 2} y={panel.height / 2} width={panel.width - 0.4} height="0.12" radius="0.06"/>
</panel>
```

## Buttons

A `<button>` makes what it holds something to press on the lock screen. It sits where inline
elements do, in a line or straight in a panel, and holds inline elements; in a free panel it is a
line of its own, placed by its own `x` and `y`. Where what it holds is drawn is where it can be
pressed.

| Attribute | Done when |
|---|---|
| `action` | the button is pressed: pressed with the left mouse button, a pen or a finger, and let go over it |
| `longpress` | it is held down for 0.6 seconds; letting go then does nothing more |
| `wheel-up`, `wheel-down` | the mouse wheel turns over it |

A button needs at least one of them, or a call of its component's backend in their place:
`on:press={service.name(...)}`, `on:longpress`, `on:wheel-up` and `on:wheel-down`, each instead of the
attribute of the same moment ([The backend](#the-backend)); with a frontend script, `on:press={name(...)}`
runs one of its functions instead ([The frontend script](#the-frontend-script)). Each attribute names
an action, as words:

| Action | What it does |
|---|---|
| `wake` | wakes the lock screen, as a key would |
| `component.page.next`, `component.page.previous` | turns this placement's page on, or back, going round |
| `component.page.set:N` | turns to page N |
| `system.volume.step:+N`, `system.volume.step:-N` | turns the volume up or down by N percent (1 to 100), unmuting it |
| `system.volume.set:N` | sets the volume to N percent (0 to 100), unmuting it |
| `system.mute.toggle` | mutes the sound, or unmutes it |
| `system.brightness.step:+N`, `system.brightness.step:-N`, `system.brightness.set:N` | the built-in screen's brightness, as the volume |
| `display.off` | turns the displays off; the next key, click or touch lights them again, without waking the screen |
| `media.toggle`, `media.play`, `media.pause` | plays or pauses what is playing |
| `media.next`, `media.previous` | skips to the next or previous track |
| `media.seek:+N`, `media.seek:-N` | moves on or back N seconds (1 to 3600) in the track |
| `media.progress.set:N`, `media.progress.step:+N`, `media.progress.step:-N` | moves to N percent of the track (0 to 100), or on or back by N percent |
| `wallpaper.volume.step:+N`, `wallpaper.volume.step:-N`, `wallpaper.volume.set:N` | turns the theme's background music up or down by N percent, or sets it to N percent (0 to 100) of what the theme and the AnimeLogon app give it, unmuting it |
| `wallpaper.mute.toggle` | mutes the background music, or unmutes it |
| `theme.next`, `theme.previous` | shows the next or previous installed theme: the favourites first, then the rest as the library lists them, going round |

The volume is that of the output device the signed-in person uses (when nobody is signed in, the
one they used last). The brightness is the built-in screen's: a computer without one, such as a
desktop with monitors, does nothing for those actions and `system.brightness` is `nil`.

The media actions act on what `media` shows: what plays in the session of the person who locked
the computer, through Windows' media controls. They work only on that person's lock screen, and
only while the AnimeLogon app shows what is playing; on the start-up screen, where nobody is
signed in, they do nothing. What the component shows changes at once to what was asked, playing or
paused, the new place in the track, until what plays answers a moment later.

The wallpaper and theme actions last as long as the lock screen is up: nothing is saved, and the
next time it comes up it shows what the AnimeLogon app says. The music's level is a share of what
the theme and the app give it, so it never plays louder than that. `theme.next` and
`theme.previous` pass over themes whose wallpaper is a scene or a plugin, and do nothing while one
is shown.

The pages are this placement's own and start at 1 each time the screen comes up: `<meta pages="3">`
says how many there are (1 to 20, 1 when not written), and the markup reads `component.page` and
`component.pages` to show each.

`sound="assets/click.m4a"` on a button plays that sound each time it does one of its actions
([Sounds](#sounds)).

A press anywhere else wakes the lock screen, as it always has; the right and middle buttons always
do. A pen or finger that swipes up from near the bottom edge wakes it even when it starts on a
button, and with the screen dark the first press only lights it. A component that fills the
screen with buttons should have one that wakes it. The AnimeLogon app can switch pressing off
altogether, and then every press wakes the screen.

`hover:` and `pressed:` change attributes while the button is hovered by the mouse or held down,
easing there and back; `pending:` while the button's call of the backend waits for its answer.
Written on the button they change `opacity`, `scale`, `rotate`, `dx` or `dy` of everything it holds;
written on an element in it, anything of that element that can ease.

```svelte
<meta format="2" name="Two pages" pages="2"/>

<panel anchor="top-right" size="4">
  <line>
    <button action="component.page.next" hover:opacity="1" pressed:scale="0.92">
      <text opacity="0.8">{component.page == 1 and time.text or time.dayname}</text>
      <text font="Segoe Fluent Icons" size="0.5" space="0.3" opacity="0.6" hover:opacity="1">&#xE76C;</text>
    </button>
  </line>
</panel>
```

## Sliders

A `<slider/>` is a bar the person drags: pressed anywhere along it, or dragged, it sets the value
its `bind:value` names to how far along the pointer is, and the mouse wheel over it moves the
value by `step`. It is drawn as a `<bar>` filled to that value, with a round knob `thumb` em
across at the end of what is filled (0, the default, for none), and sits where inline elements do;
in a free panel it is placed by its own `x` and `y`. Turned with `rotate` it is dragged along
where it is drawn: `rotate="-90"` stands it up, empty at the bottom.

| `bind:value` | What it sets |
|---|---|
| `{system.volume}` | the volume, unmuting it |
| `{system.brightness}` | the built-in screen's brightness |
| `{media.progress}` | where the track is: dragged, it moves there once the drag rests; empty for a track of no known length |
| `{wallpaper.volume}` | the theme's background music, for as long as the screen is up, unmuting it; empty when there is none |
| `{name}` | with a frontend script, its variable `name`, from 0 to 1, written as the name alone ([The frontend script](#the-frontend-script)) |

Its value is empty while it is not known. `step` is a share of its length, 0.02 when not written.
`hover:` and `pressed:` change its own attributes that can ease, `thumb` and `thickness` among them.
It is pressed within a box around its track at least 0.6 em tall, however thin it is drawn.

The volume and media keys never wake the lock screen: Windows does what they say while it stays
up, and a component reading `system.volume` shows the change.

```svelte
<meta format="2" name="Volume" author="..."/>

<panel anchor="bottom-right" size="4" margin="6">
  <backdrop shape="plate" opacity="0.3" blur="0.3"/>
  <line>
    <button action="system.mute.toggle" pressed:scale="0.9">
      <text font="Segoe Fluent Icons" size="0.6" opacity="0.8">{system.mute and "\u{E74F}" or "\u{E767}"}</text>
    </button>
    <slider bind:value={system.volume} length="5" thickness="0.1" thumb="0.32" space="0.35"
            opacity={system.mute and 0.4 or 1} hover:thumb="0.4"/>
  </line>
</panel>
```

## Sounds

A component can play short sounds: a click when a button is pressed, a chime on the hour, a
reminder. They are heard only where the AnimeLogon app lets components make sound (Sound, Component
sounds, in its settings), which is off until the person switches it on, and never while the screen
is off or once it has been woken.

- `sound="assets/click.m4a"` on a `<button>` plays each time the button does one of its actions.
- `<sound src="assets/chime.m4a"/>`, in a panel or a line, plays as it comes into the component:
  inside an `{#if}` it plays each time the condition turns true. One already there when the screen
  comes up does not play.

A sound is a file in `assets/` ending `.wav`, `.mp3`, `.m4a`, `.aac`, `.flac` or `.wma`, named
outright, 10 seconds long at most. The import decodes it with Windows' own decoders and refuses one
it cannot decode. `volume` (on `<sound>`) is 0 to 1, 1 when not written, under the volume the person
gives component sounds. Sounds play over the background music; at most four at once, and the same
sound does not start again within 80 milliseconds of its start.

```svelte
<meta format="2" name="Chime" pages="2"/>

<panel anchor="bottom-left" size="7" margin="6">
  {#if time.minute == 0}
    <sound src="assets/chime.m4a" volume="0.8"/>
  {/if}
  <line>
    <button action="component.page.next" sound="assets/click.m4a">
      <text>{component.page == 1 and time.text or time.date}</text>
    </button>
  </line>
</panel>
```

## Keys

This is for the rare component that shows more when a key is pressed. Nearly every component
should leave the keyboard alone: a button does the same, without the limit below.

`<keys take="space" action="component.page.next"/>`, at the top of the file, takes a key: pressed
while the lock screen is up, it does the action, any a button may name, and the screen stays up.
But only **one key press each time the lock screen comes up** goes to a component, whichever
component takes it. After that every key wakes the screen as it always has, a key a component
takes too. The press that went to the component is not typed into the password box. A key pressed
with Ctrl, Alt or a Windows key held is always Windows', and with the screen dark the first press
only lights it.

`take` names one key: `a` to `z`, `0` to `9` (the row above the letters), `space`, `enter`, `tab`,
`backspace`, `delete`, `insert`, `home`, `end`, `pageup`, `pagedown`, `up`, `down`, `left`,
`right`, or `f1` to `f24`. Esc, F11 and Fn always wake the screen and cannot be taken, nor can the
volume and media keys. A component takes at most 8 keys, each once. When components on the screen
take the same key, it goes to the one placed first in the primary display's theme. AnimeLogon does
not promise that a key reaches a component, and when the AnimeLogon app switches pressing off, no
component takes any key. A frontend script takes keys with `on_key("space", fn)` instead, under the
same rules and the same one press ([The frontend script](#the-frontend-script)).

```svelte
<meta format="2" name="Details on a key" pages="2"/>

<keys take="space" action="component.page.next"/>

<panel anchor="bottom-left" size="7" margin="6">
  <line><text weight="semibold" figures="tabular">{time.text}</text></line>
  {#if component.page == 2}
    <line gap="0.15" transition:fade><text size="0.32">{time.date}</text></line>
  {/if}
</panel>
```

## Glass and blending

A `<backdrop shape="plate" blur="0.3"/>` blurs what is under its plate (`blur` in em, up to 2), with
its `color` at its `opacity` laid over the blur as a tint: white to brighten, black to darken. A
panel's `blend` lays all it draws over what is under it as `normal` (the default), `multiply`,
`screen` or `overlay`. Both see the wallpaper and the panels drawn before; the app's live preview,
drawn apart from its wallpaper, shows a plate's tint without the blur and blends over nothing.

## Reflection

A panel can stand on glass: mirrored across one edge of its box, fading away from it. The component
declares the ready-made `<reflection/>` in `<settings>` (in its `<properties>`, as a rule), with the
defaults it comes with, and names it in the panel's `extend`; the person can turn it on, off or change
any value for each placement under Properties in the theme editor.

```svelte
<settings>
  <properties>
    <reflection edge="bottom" opacity="0.45" length="0.7" gap="0.05" angle="-20"/>
  </properties>
</settings>

<panel anchor="bottom" size="6" extend="reflection">...</panel>
```

| Setting | Default | What it is |
|---|---|---|
| `edge` | `none` | `bottom`, `top`, `left` or `right`: the edge of the panel's box the reflection appears beyond (the box around a plate backdrop, if it has one). `none` draws none. |
| `opacity` | `0.4` | 0 to 1: how strong it is right at the edge. |
| `length` | `0.6` | 0.1 to 1: how far it fades to nothing, as a share of the panel's size across that edge. It never shows more than the panel. |
| `gap` | `0.05` | 0 to 1 em: how far beyond the edge it starts. |
| `angle` | `0` | -75 to 75 degrees: folds it about the edge, in perspective. Positive folds it towards the viewer, like the other wall at a corner; negative lays it back, like a floor. |
| `blur` | `0` | 0 to 0.5 em: softens it. |

The reflection shows all that a panel draws, its backdrop and shadows too, but not the blur of glass;
it is not part of the panel's box, so it does not move the panel or take presses. Only the panels
that name it have one: give the words above a spectrum a panel of their own, without `extend`, if only
the spectrum should be mirrored. A short, wide panel such as a spectrum reflects best.
`format2-reflection` is an example.

## Motion

Format 2 elements can move on their own. The lock screen draws them as they move, no faster than
its frame rate cap; the AnimeLogon app's previews show one moment.

**Easing.** Wrap an attribute's whole value in `tween(value, seconds)` (0.3 by default) or
`spring(value, stiffness, damping)` (0.15 and 0.8 by default) and each new value is reached smoothly
rather than at once: `sweep={tween(battery.level * 360, 0.8)}`. A text whose words are one such
number counts its way there, written with as many decimals as the value has:
`<text>{tween(battery.percent, 1)}</text>`. Numbers and colours ease; the first value is drawn as it
is.

**Transitions.** An element, a line or a panel inside a block may come in and go out when the block
shows or hides it: `transition:fade` both ways, or `in:rise`, `out:zoom` one way each, with `fade`,
`rise` (up a little while it fades in, down while it fades out) or `zoom` (a little larger while it
fades). Give the seconds as `transition:fade={{ duration = 0.5, delay = 0.1 }}` (0.3 and 0 by
default). Transitions play for what changes after the screen first shows the component; a panel's
`enter` is still how it comes in then. What goes out keeps its place until it is gone.

```svelte
{#if media.state == "playing"}
  <line transition:rise><text>{media.title}</text></line>
{/if}
```

**Keyframes.** An `<animate/>` inside an element plays one of its number or colour attributes
through `values` (`"0; 1; 0.5"`, two to 64, evenly spaced in time) or from `from` to `to`, over
`duration` seconds (1) after `delay` (0), `repeat` times (a whole number, or `forever`; 1 by
default), each time forwards, or with `direction="alternate"` forwards then backwards. `easing` is
`linear`, `ease` (the default), `ease-in`, `ease-out` or `ease-in-out`, applied between each pair of
values. It starts when its element is first drawn; before its delay the attribute is its own, and
after the last time the last value holds. A panel's `<animate>` plays the panel's own attributes.

```svelte
<shape kind="ellipse" width="0.2" height="0.2" color="#FF6060">
  <animate attribute="opacity" values="1; 0.25; 1" duration="2.4" repeat="forever"/>
</shape>
```

**Values.** Write an attribute as `name="text"`, `name="text {expression} text"`, `name={expression}`,
or bare (`hang` is `hang="true"`). A value an attribute cannot take, or `nil`, leaves it at its
default.

## Blocks

```svelte
{#if battery.percent and battery.percent < 20}
  <text color="#FF6060">{battery.percent}%</text>
{:else if battery.percent}
  <text>{battery.percent}%</text>
{:else}
  <text opacity="0.6">no battery</text>
{/if}

{#each {"Write", "Meet", "Shop"} as task, i}
  <line><text strike={i == 1}>{i}. {task}</text></line>
{:else}
  <line><text>Nothing to do</text></line>
{/each}

{@const ring = (battery.level or 0) * 360}
<shape kind="ring" sweep={ring}/>
```

`{#each list as item, index}` repeats its body for each item of a list (positions from 1); its
`{:else}` shows when the list is empty or missing. `{@const name = expression}` names a value for
what follows it in the same block. Blocks may hold panels, lines, inline elements, or words in a
`<text>`.

## Expressions

The expression part of Lua 5.4: numbers, strings, `true`, `false`, `nil`, `a.b`, `a[1]`,
`{1, 2, x = 3}`, `+ - * / // % ^`, `..`, `== ~= < <= > >=`, `and`, `or`, `not`, `#`. Functions:
`math.floor`, `math.ceil`, `math.abs`, `math.min`, `math.max`, `math.sqrt`, `math.sin`, `math.cos`,
`math.atan`, `math.pi`, `math.huge`, `round`, `clamp(x, lo, hi)`, `lerp(a, b, t)`, `upper`,
`lower`, `sub(s, i, j)`, `len`, `string.format` (`%d %i %x %X %f %F %e %E %g %G %s %%`), `tostring`,
`tonumber`, and around a whole attribute value `tween` and `spring` ([Motion](#motion)).

`days(date)` counts the days from today to a date written `YYYY-MM-DD`, such as a `<date>` setting's
value: 0 on the day, negative once it is past, `nil` for anything that is not a date. `Time.language`
is the clock's language as a locale name (`zh-CN`, `ja-JP`, `en-US`), for words a component brings in
several languages of its own. Together they make a countdown:
`{days(Settings.day) > 0 and days(Settings.day) .. (sub(Time.language, 1, 2) == "en" and " days" or "天") or ""}`.

A missing value is `nil`, and `nil` in arithmetic or concatenation gives `nil`, which draws
nothing: `{w.temp .. "°"}` shows nothing until there is a temperature. Fall back with `or`:
`{battery.percent or "--"}%`. AnimeLogon evaluates expressions itself, with a bound on the work one
evaluation may do.

## Data

| Name | Fields |
|---|---|
| `time` | `hour`, `minute`, `second`, `year`, `month`, `day`, `weekday` (1 Monday to 7 Sunday); `text`, `ampm`, `date`, `long`, `dayname`, `monthname`: words in the clock's style and language, as format 1's `{time}`, `{ampm}`, `{date}`, `{date.long}`, `{weekday}` and `{month}` |
| `battery` | `percent` (0 to 100), `level` (0 to 1), `seconds_left`, `saver`; `state`: `none`, `charging`, `discharging`, `plugged`; `remaining`, `remaining_long`, `status`, `glyph` as words |
| `power` | `source`: `none`, `battery`, `mains`; `status` as words |
| `media` | `state`: `none`, `playing`, `paused`; `title`, `artist`, `album`, `app`; `position` and `duration` in seconds, `progress` (0 to 1); `position_text`, `duration_text`, `glyph`, `status` as words; `cover`, the picture of what plays for an `<image>`'s `src`, while its app gives one ([Images](#markup)) |
| `session` | `state`: `locked` while somebody signed in has locked the computer, `startup` on the screen nobody is signed in to; `user` while locked |
| `user` | `picture`, the account picture of the person who locked the computer, for an `<image>`'s `src`, while locked and they have one ([Images](#markup)) |
| `settings` | this placement's settings |
| `component` | `page`, this placement's page from 1, and `pages` ([Buttons](#buttons)) |
| `system` | `volume` (0 to 1), `mute`, and `device`, the output device's name as Windows shows it, while there is an output device; `brightness` (0 to 1) of the built-in screen ([Sliders](#sliders)); how busy the machine is: `cpu` (0 to 1, processor time over the last second), `memory` (0 to 1) with `memory_used` and `memory_total` in bytes, `disk` (0 to 1, the space in use on the drive Windows is on) with `disk_free` and `disk_total` in bytes, `gpu` (0 to 1, the busiest engine of any graphics adapter, as Task Manager counts it; empty where Windows keeps no such counts), `uptime` (seconds since Windows started) and `restart` (`true` while Windows waits for a restart to finish installing updates); `cpu_history`, `memory_history` and `gpu_history`, lists of the last 60 readings, one a second, oldest first, kept since the screen came up, for a [chart](#charts) |
| `network` | `state`: `none`, `local` (a network, but not the internet), `internet`; `kind`, what carries the connection to the internet: `none`, `wifi`, `ethernet`, `cellular`, `other`; `name`, the Wi-Fi network's name, else the network's as Windows names it; `signal` (0 to 1) of a Wi-Fi connection |
| `keyboard` | `caps`, whether Caps Lock is on; `language`, the input language the password box would take, as a locale name (`en-US`, `zh-CN`) |
| `wallpaper` | `volume` (0 to 1, of what the theme and the AnimeLogon app give the music) and `mute` while the theme has background music to play ([Buttons](#buttons)) |
| `panel` | inside a panel: `width` and `height` of its box in em, 0 where it is as large as what it holds ([Where the person puts it](#where-the-person-puts-it)) |
| `store` | the component's own data: what the person fills in on the Feed page, by module id ([The Feed and the store](#the-feed-and-the-store)); one copy for the whole computer, the same on every person's lock screen and on the start-up screen |
| `service` | `ready`, `true` while the component's backend is up to take calls ([The backend](#the-backend)) |
| `notifications` | `count`, the notifications in the notification center of the person who locked the computer; `latest`, a list of the newest five, each `{app, title, text, minutes_ago}` (`title` is a notification's first line, `text` the rest); while locked |
| `calendar` | the next event in that person's calendars that has not ended, within a week: `title`, `location`, `all_day`, `minutes` (until it starts, rounded up; 0 once it has), `ongoing`, `time` (when it starts, in the clock's style; not for an all-day event), `dayname`, `today`; while locked |
| `focus` | `active`, while a focus session runs; `do_not_disturb`, while Do not disturb holds notifications back; while locked |

Anything without a value is `nil`, words that would be empty included. A component is evaluated
again when what it reads changes: each minute, each second if it reads `time.second`, while music
plays if it reads where playback is, and when the battery, the music, the volume, the brightness,
the wallpaper, the network, the keyboard or its store changes, or (for `system.cpu` and the rest of how busy the
machine is) when the reading moves, at most each second. `system.uptime` is as of each evaluation:
it moves each minute, or each second for a component that reads `time.second` too. The machine,
network and keyboard are read only while a component on the screen reads them. The cover and the
account picture change the component when they change; the person's session prepares them only while
a component of a theme in use reads them. The same goes for notifications (looked at every few
seconds), the calendar (every minute) and focus (every two seconds). Windows gives notifications and
calendars only where Settings > Privacy & security > Notifications and > Calendar let apps read them;
otherwise they have no value.

## In the component library

The AnimeLogon app lists every installed component on its Components page, by kind, with a picture
of each. `<meta>` says which kind and which picture:

```svelte
<meta format="2" name="Today" author="you" category="tasks" preview="assets/preview.png"/>
```

`category` is one of these words: `time` (time and date), `weather`, `media` (media and music),
`tasks` (schedule and tasks), `system` (system status), `text` (text and greetings), `picture`
(pictures and decoration), `control` (controls). A component that says none, or a word this version
does not know, is listed under Other. Where it came from -- built in, installed on its own, with a
theme -- and what it can do are worked out by AnimeLogon, not said.

`preview` names an image among the component's assets, shown in place of the component: a
screenshot of it on a lock screen, at 16:10 or wider. Without one, AnimeLogon draws the component
itself, on its own over the wallpaper in use, with made-up battery and music, and with its Feed
modules' **samples** in place of its store -- the page does not start its backend. A module gives its
sample as `sample`, and a list as `<item>`s whose attributes are its fields' samples:

```svelte
<feed>
  <text id="city" label="City" sample="Shanghai"/>
  <list id="tasks" label="Tasks">
    <text id="title" label="Task" required="true"/>
    <toggle id="done" label="Done"/>
    <item title="Hand in the report" done="true"/>
    <item title="Call home"/>
  </list>
</feed>
```

A sample is written as the value it stands for: a toggle's `true` or `false`, a number, a place's
`"lat,lon"` or `"lat,lon,name"`, any other module's text as it is. It must be a value the module takes,
and a list gives at most 20 items. Samples are never written to the store and never shown on the lock
screen.

## Before it is installed

Before a component comes in, and before a theme that brings components comes in, the AnimeLogon app
lists what each of them can do beyond showing things, as worked out from the component itself, and
nothing is installed unless the person goes on. A component that does none of these shows nothing:

| Listed | When the component |
|---|---|
| What's playing | reads `media` |
| Album cover | reads `media.cover` |
| Account picture | reads `user.picture` |
| Notifications | reads `notifications` |
| Calendar | reads `calendar` |
| Focus and Do not disturb | reads `focus` |
| Media control | has a media action (on a button, a key or in `<actions>`) or a slider on `media.progress` |
| System volume | has a `system.volume` or `system.mute` action (on a button, a key or in `<actions>`), or a slider on `system.volume` |
| Screen brightness | has a `system.brightness` action (on a button, a key or in `<actions>`), or a slider on `system.brightness` |
| Keys | takes keys with `<keys>` or a frontend script's `on_key`, each named |
| Sounds | has a `<sound>` or a button's `sound` |
| Background script | has a backend script ([The backend](#the-backend)) |
| Pushed data | listens on push channels, each named ([Push channels](#push-channels)) |
| Events | emits on push channels, each named |
| Interface script | has a frontend script ([The frontend script](#the-frontend-script)) |
| Internet access | lists addresses on the internet in `<network>`, each with its `label` (a backend's and declared sources' requests go only there) |
| Local network access | lists addresses in the local network, apart, each with its `label` |
| Your own server | names a `<host>` module in `<network>` |
| Access tokens | has `<secret>` modules, each with where it may be sent |

The confirmation is shown at every import, an update's too: an update that lists more addresses is
confirmed like a new component.

`component_check` prints the same list.

## Checking and looking

- `component_check component.alc` (or the folder's `.alcomp`) reads it as the importer does,
  decodes every asset (saying how an animated image plays and which parts a Lottie animation
  names), and says what it reads. A `segment` naming a part the image does not have is an error.
- `skin_preview picture.png out.png --skin component.alc [--startup] [--data sample]
  [--time 21:05:30] [--motion 0.5] [setting=value ...]` draws it over a picture, as on a lock screen
  or, with `--startup`, on the start-up screen. Animated images show their poster, as the app's
  previews do, unless `--motion` says how many seconds after the component came up to draw it.
  `--store store.json` gives it a store, a JSON object (an array is a list, an object a table) as the
  Feed page would have filled it.
- `feed_cli read|write|remove <id> ...` reads and writes an installed component's store as the Feed
  page does, through the AnimeLogon service and its checks (`feed_cli --sandbox <folder>` on a
  sandbox's copy).
- `animelogon.exe --sandbox <folder> push <channel> <file.json | ->` pushes to a sandbox's components
  as the service would to installed ones ([Push channels](#push-channels)).

### Developing with component_dev

`component_dev <folder>` runs a component from its own folder on the desktop, without a lock screen
and without installing it. Use it for any component with a backend, declared sources, a frontend
script, Feed modules, push channels or a network list.

```powershell
component_dev my-component                       # the folder that holds component.alc
component_dev my-component --startup --wallpaper D:\pictures\sea.jpg --display 2560x1440 rows=4
component_dev my-component --shot out.png --seconds 5   # no window: runs 5 seconds, writes the picture
```

- The window draws the component as the lock screen draws it, on a display of the given size (the
  primary display's by default), over a dark, light or picture backdrop. Buttons hover, press, hold
  and call the backend; sliders drag; the one key a component may take each time the screen comes up
  goes to it. A press elsewhere, or any other key, would wake the lock screen: the log says so.
- The backend, the frontend script and the requests run as on a lock screen: `backend.exe`,
  `frontend.exe` and `fetcher.exe` in the same sandboxes, with the same network list and the same
  `{secret.x}` substitution. They run from your account, on your desktop; AnimeLogon itself never runs
  a component there.
- Declared sources run in the backend as on a lock screen, a component with sources and no script
  included; on the start-up screen nothing starts for them, as on a computer. A source that names a
  setting keeps an entry for each value, and the picture shows the placement's own: change the setting
  under **Settings** and the source is fetched for the new value.
- Pictures the backend makes (`picture()`, an `<image-url>` source) are checked, kept and let go as
  AnimeLogon keeps them -- at most 64, 16 million pixels in all, one the store no longer names after two
  minutes -- in the tool's folder rather than the computer's, and the picture draws them from there.
- Saving any file in the folder loads the component again and starts its scripts afresh; the store is
  kept. A `component.alc` that does not read leaves the last good one on the screen and shows the
  error. `component_check` checks each version as an import would.
- The panel beside the picture switches between a lock screen and the start-up screen, a backend that
  is down (calls answer `unavailable`, `service.ready` is false), and a computer without a network
  (each request fails with `failed`; `network.*` says none). **Restart** brings the screen up again
  and forgets the crash counts; **Empty store** empties the store and the private block, as for a
  component just installed; **Sample data** writes the Feed modules' `sample` values.
- **Store** shows both blocks and takes edits, as far as a backend could write them; a running backend
  hears of an edit as a Feed change. **Feed** fills in each module as the Feed page does, with its
  rules. **Push** pushes on the channels the component listens on and lists what its backend emits.
  **Settings** sets the placement's settings; the backend hears of them in `on_instances`.
- **Calls & requests** lists each call of the backend with its answer and how long it took, and each
  request with its status and size (`binary` for `fetch(url, {binary = true})`), or the reason it
  failed: `blocked` when the network list does not cover the address. A declared source's requests
  are listed as `source <id>`, and each source with when it last succeeded, when it was last tried and
  its error, for each of its entries. The line under the switches says how many pictures are kept.
  **Log** has everything the scripts print and what the sandboxes and the screen say. Each line is
  printed in the console too.
- Actions the lock screen carries out for the machine (`system.volume.set:30`, `media.toggle`,
  `wallpaper.mute.toggle`) change the sample data instead, so that what shows them moves; the rest
  are only logged. `<sound>`s are not played.
- The tool keeps the store, the pictures (`pictures\`), what the frontend keeps, the crash counts and
  the secrets you enter in its own folder, `%LOCALAPPDATA%\AnimeLogonDev\<folder name>-<hash>`
  (`--scratch <dir>` for another), never in AnimeLogon's data. Secrets there are encrypted for your
  Windows account.
- `--shot` runs without a window or panel for `--seconds` (3 by default), then writes the picture as
  a PNG and ends: what the component shows once its scripts have started, for looking at it from a
  script or an AI assistant.

`component_dev` is built with the other tools and needs `backend.exe`, `frontend.exe`, `fetcher.exe`,
`component_check.exe` and `WebView2Loader.dll` beside it, as in the build's `bin\Release` folder.

### Troubleshooting on a computer

On an installed component, the component library in the AnimeLogon app shows **Troubleshooting** in
a component's details when it has a backend or a frontend script: its last crash, with when, which
script and why, and **View logs**, which shows each of its logs read-only, with **Copy**:

| Log | File |
|---|---|
| Background script (lock screen) | `%LOCALAPPDATA%\AnimeLogon\backends\<id>.log`: your own lock screens only; another person's are in theirs |
| Background script (sign-in screen at startup) | `%ProgramData%\AnimeLogon\logs\backends\<id>.log` |
| Interface script | `%ProgramData%\AnimeLogon\logs\frontends\<id>.log` |

A crash or timeout is a line of its own, `backend failure (2 in a row): a call was not answered within
10 seconds` or `frontend failure: ...`; the details show the newest. When a script has failed three
times in a row (`backend-health.ini`, `frontend-health.ini`) they say it will not start until the
component is updated. A script's own `print` output never counts as a crash, unless it starts with
the same words.
