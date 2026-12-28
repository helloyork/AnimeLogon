// Format 2 components: one file, component.alc, in the component's folder next to its assets\ and
// lib\. It is written like a Svelte component:
//
//   <meta format="2" lang="en" name="Weather" description="..." author="someone"/>
//   <settings> ... </settings>                 what each placement can adjust (the theme editor)
//   <strings lang="ja"> ... </strings>         its words in another language, one table each
//                                              (alctext.h)
//   <feed> ... </feed>                         data the person keeps for the component (the Feed page)
//   <permissions> ... </permissions>           what it may do beyond showing things: the addresses
//                                              it reaches, the keys it takes, the volume, what plays
//   <namespace name="you.today"> ...          what other programs may call, and its events
//   <fetch id="wx" type="json" url="..."/>     what a built-in backend fetches, read as wx
//   <script lang="lua" context="service">      its backend
//   <script lang="lua">                        its frontend script
//   ...markup...
//
// The markup is elements with attributes, text inside <text>, `{expression}` wherever a value
// goes, and blocks: {#if c}...{:else if c}...{:else}...{/if}, {#each list as item, i}...{:else}...
// {/each}, {#key value}...{/key} and {@const name = expression}. Attributes are written name="text", name="text {expr}",
// name={expr} or bare (true); directives are on:event={handler}, bind:value={...},
// hover:/pressed:/pending:attribute="...", and transition:/in:/out:name={params}. Expressions are
// expr.h's.
//
// The file is read here once, when the component is imported, and kept compiled: the logon screen
// never reads the text. Scripts are kept as text for the script hosts; nothing here runs them.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/css.h"
#include "animelogon/expr.h"
#include "animelogon/xml.h"

namespace animelogon::alc {

constexpr size_t kMaxBytes = 512 * 1024;  // the whole file, with the files it imports
constexpr size_t kMaxImportDepth = 8;      // files imported through one another
constexpr size_t kMaxNodes = 4096;        // markup nodes
constexpr int kMaxDepth = 32;             // markup nesting
constexpr size_t kMaxExpressions = 4096;
constexpr size_t kMaxSettings = 320;  // in groups and ready-made groups too
constexpr size_t kMaxGroups = 32;     // groups and ready-made groups
constexpr size_t kMaxLabel = 80;

// --- settings: what each placement of the component can adjust ------------------------------
//
// <settings> is laid out as the component's page in the theme editor is. A setting written straight
// in it is on the first card; one written in a <toggle> shows under that switch, and one written in
// an <option> of a <choice> under that choice while the option is chosen; a <group> is a card of its
// own, and in <properties> a row of the Properties card that opens to a page. A ready-made
// group (Preset) is a group whose settings AnimeLogon fixes, so that a <panel> naming it in `extend`
// can be drawn with them. A setting in a group is read as Settings.<group>.<id> and kept under
// <group>.<id>.
//
// A <picture> holds a picture the person chose from their own computer: its value is the id of the
// picture the library keeps for it (files.h, 64 lowercase hex digits), or none; it takes no default.
// Expressions read it as a data picture, "file#<that id>", while one is chosen and its pixels are
// there, and as nil otherwise (IsDataPicture, Moment::pictures).

enum class SettingKind { Number, Toggle, Choice, Color, Text, Font, Place, Date, Colors, Picture };

struct Option {
    std::wstring value, label;
};

struct Setting {
    SettingKind kind = SettingKind::Number;
    // `id` is the key its value is kept under, <group>.<name> in a group and `name` alone otherwise;
    // `name` is its own id, as written. `fallback` is the default value as written.
    std::wstring id, name, label, detail, fallback;
    std::vector<Option> options;               // Choice
    double min = 0, max = 100, step = 1;       // Number
    // Number: how the page shows the value (unit="..."): "percent" a share from 0 to 1 as a percentage,
    // "em", "seconds", "hz", "degrees" or "times" after the number, "weight" a font weight picked from
    // its named weights; empty for a plain number. With `zeroNone` (zero="none") the page says None at 0.
    std::wstring unit;
    bool zeroNone = false;
    size_t length = 128;                       // Text: the most characters, 128 at most (settings.ini's)
    // Choice: where more options come from, a Feed module, as the reference names it (from={...}):
    // Feed.<id> for a list of words, each an option, or Feed.<id>.<field> for a list of tables, each
    // item's <field> an option (OptionsFrom). Empty for none.
    std::wstring from;
    std::wstring group;   // the id of the group it is in; empty at the top level
    std::wstring parent;  // the key of the <toggle> or the <choice> it is written in; empty for none
    bool whileOff = false;  // in a toggle: shown while the switch is off (while="off"), not on
    // In a choice: the value of the <option> it is written in, shown while that option is chosen.
    // Empty for one written in a toggle or nowhere.
    std::wstring whileOption;
    // default={Settings...}: the key of the setting of the same kind whose value in effect it takes
    // while the placement keeps none of its own. Empty for a default written out.
    std::wstring follows;
    // A field of a ready-made group as AnimeLogon gives it, in AnimeLogon's words; not one a component
    // writes in the group itself.
    bool readyMade = false;
};

// A ready-made group: <animation/> (how a panel comes in), <shadow/>, <reflection/>, <backdrop/>,
// <texteffects/>, <textstyle/>, <blend/> (how a panel is laid over what is under it) or <datetime/> (the date's
// format and the language of the whole component, in place of the clock settings'; no element names it in extend).
// None for a <group> the author writes, whose settings mean what the author makes of them.
enum class Preset { None, Animation, Shadow, Reflection, Backdrop, TextEffects, TextStyle, Blend, DateTime, Glow };

struct Group {
    std::wstring id;
    std::wstring label;       // as written; empty for a ready-made group's own name
    Preset preset = Preset::None;
    bool properties = false;  // written in <properties>: a row of the Properties card
    std::wstring toggle;      // toggle={Settings...}: the key of the switch its row or card carries; empty for none
    // toggle={Settings.look == "card"}: `toggle` is then the key of a choice, and the group means something, and
    // the page shows it, only while this option of it is chosen; empty for a switch.
    std::wstring option;
    // A ready-made group's fields the person is not offered: those its `without` names that the tag gives a
    // value, and what only the author sets (a backdrop's recolors, glow-reach, sheen and around). Each has the value
    // written, or follows the setting whose key is `follows`.
    struct Fixed {
        std::wstring field, value, follows;
    };
    std::vector<Fixed> fixed;
    // <textstyle show="...">: it has a switch of its own, <group>.show, without which what extends it is not
    // there at all.
    bool shows = false;
    // A <backdrop/> that writes its fill: one that does not is drawn as before there was one, a glow with a
    // blur as a plate.
    bool filled = false;
};

// The tag of a ready-made group ("animation"...); empty for None.
const wchar_t *PresetName(Preset preset);
// Whether `tag` is a ready-made group's, and whether any element that holds words may extend it: a text
// style, text effects, a backdrop, a glow. The others are a panel's. A <spectrum>, an <img>, an <svg>
// and a <chart> may extend a glow alone.
bool IsReadyMade(const std::wstring &tag);
bool ForAnyElement(const std::wstring &tag);
// The settings of a ready-made group as setting ids, each with the attribute it is drawn as: an
// animation's effect, delay and duration are a panel's enter, enter-delay and enter-duration, and a
// backdrop's padding_x its padding-x. Ranges, defaults and options are skin::PresetFields'.
std::wstring PresetAttribute(Preset preset, const std::wstring &field);

// Whether `value` is one this setting can take, written as settings.ini keeps it: a number,
// "true"/"false", an option's value, #RRGGBB[AA], text, a font family, "lat,lon", or a picture's
// library id (files::IsFileId) or "" for none. A choice with options from the store takes any short
// word as well (FromStoreValue), since its options come and go with the store, and "" (none chosen) too.
bool IsValue(const Setting &setting, const std::wstring &value);
// The most characters of an option's value, and how many options one choice offers from the store.
constexpr size_t kMaxOptionValue = 64;
constexpr size_t kMaxStoreOptions = 64;
// The shape of a setting's (or a Feed module's) id: a lowercase letter, then lowercase letters,
// digits and _, 32 at most. Expressions read it as settings.<id>, so it is a Lua name.
bool IsSettingId(const std::wstring &id);
// The shape of a key a setting's value is kept under: an id, or a group's id, a dot and an id.
bool IsSettingKey(const std::wstring &key);
// The setting's value as expressions read it: a number, a boolean, a string, or for a place a
// table {lat, lon, id, tz, names, name} (alcplaces.h), its name in `language` (a locale name; English
// where empty). `stored` is the value kept for the placement, if any and usable. A choice from the
// store with none chosen is nil. A picture is "file#<its id>" (PictureValue) while one is chosen, nil
// otherwise: whether its pixels are there is for the moment it is drawn at (Moment::pictures).
expr::Value ValueOf(const Setting &setting, const std::wstring *stored, std::wstring_view language = {});
// The data picture a <picture> setting holding the library id `id` reads as: "file#<id>".
std::wstring PictureValue(const std::wstring &id);
// The options a choice with `from` offers from `store` (the component's store block, a table), after
// its own: each word of the list at Feed.<id>, or each item's <field> of a list of tables -- words,
// or numbers written as words -- the first time it appears, up to kMaxStoreOptions, each value and
// its label the same. Values that are empty, too long or hold control characters are passed over.
std::vector<Option> OptionsFrom(const Setting &setting, const expr::Value &store);

// --- the Feed: data the person keeps for the component (<feed>) -------------------------------
//
// Each module is a part of the component's store (componentdata.h) the AnimeLogon app's Feed page
// lets the person fill in, read as Feed.<id>. Whoever writes a module's key -- the Feed page, the
// component's backend, its frontend script -- the value is checked against the module's rules.

enum class ModuleKind {
    List,    // a list of items, each a table of the module's fields (scalar modules)
    Text,    // a string
    Number,  // a number
    Toggle,  // true or false
    Choice,  // one of its options' values
    Date,    // "YYYY-MM-DD"
    Time,    // "HH:MM", 00:00 to 23:59
    Place,   // a table {lat, lon, name, tz, names} (alcplaces.h)
    Status,  // a string the backend writes; the Feed page shows it and does not change it
    Note,    // words of the author's on the page, with links in them; no value
    // A personal token or a private address (an ICS link): never in the store. The service keeps it
    // apart (componentdata.h SetSecret) and gives its value to the backend alone, as Secret.<id>
    // (:read()), and to its <fetch>es' {Secret.<id>}; the markup and the frontend script see only
    // whether it is filled in. Its `length` and `pattern` check the value as for a Text. The Feed
    // page writes it and never shows it back.
    Secret,
    // The address of the person's own service (Home Assistant, a NAS): "scheme://host[:port]".
    // <permissions> may name it (<http host={Feed.<id>} .../>); so only the person writes it, on the
    // Feed page, never the backend or a script.
    Host,
};

struct FeedModule {
    ModuleKind kind = ModuleKind::Text;
    std::wstring id;             // all but a note
    std::wstring label, detail;  // a note may have no label
    std::wstring text;           // Note: its words; http:// and https:// addresses in them are links
    // Its value comes from the component's backend: the Feed page shows it and
    // does not change it. Never on a list's fields.
    bool readonly = false;
    // Never empty once written: a list with an item, a text with a character, any other value there.
    bool required = false;
    bool multiline = false;  // Text: may hold line breaks
    size_t length = 1000;    // Text: the most characters
    size_t items = 100;      // List: the most items
    std::wstring pattern;    // Text: what a text that is not empty must match (pattern.h)
    // Number: its range, and when step is above 0 the steps from `min` (from 0 without a min) it
    // takes. Date and Time: `from` and `to`, the earliest and latest it takes, as written ("" none).
    double min = -1e15, max = 1e15, step = 0;
    bool hasMin = false;
    std::wstring from, to;
    std::vector<Option> options;     // Choice
    std::vector<FeedModule> fields;  // List: its items' fields
    // Host: the schemes the person may give, "http", "https" or both (the default).
    bool http = true, https = true;
    // What the component library's picture of the component shows in its place (`sample`, or a
    // list's <item> children): never in the store, never on the lock screen. Nil when none is given.
    expr::Value sample;
};

constexpr size_t kMaxSecret = 4096;  // characters of a secret's value

constexpr size_t kMaxFeedModules = 32;  // modules of one component, notes included
constexpr size_t kMaxListFields = 16;   // fields of one list's items
constexpr size_t kMaxFeedText = 16384;  // the most characters a text module may take (its `max`)
constexpr size_t kMaxListItems = 1000;  // the most items a list module may take (its `max`)
constexpr size_t kMaxStatus = 1000;     // characters of a status
constexpr size_t kMaxNote = 1000;       // characters of a note
constexpr size_t kMaxPlaceName = 128;   // characters of a place's name

// Whether `value` is one `module` takes: the shape and every rule it declares. A list's items may
// carry fields it does not declare (a backend keeps a remote id there); those are not checked here.
// `why` says what is wrong, naming the module.
bool IsModuleValue(const FeedModule &module, const expr::Value &value, std::wstring *why);
// What of `value`, kept for a module of this name by an earlier version of the component, this one takes:
// all of it, a list without the items it does not take and those beyond its most, or nil.
expr::Value FittingValue(const FeedModule &module, const expr::Value &value);
// The module of `feed` whose id is `id`; null for none (a note has none).
const FeedModule *FindModule(const std::vector<FeedModule> &feed, std::wstring_view id);
// A store block (componentdata.h) of the modules' samples, by their ids: what the component library
// draws the component with, as if the person had filled in its Feed. Modules without one are left out.
expr::Value SampleStore(const std::vector<FeedModule> &feed);
// The most samples a list may give.
constexpr size_t kMaxListSamples = 20;

// --- the component's own data (<store>) and each placement's variables (<var>) --------------
//
// What a component keeps besides what the person fills in on the Feed page is declared, key by key,
// with its type and its default:
//   <store>                                   the Store, one for the computer: its frontend and its
//     <number id="ticked" default="0"/>       backend read and write it, the markup reads it
//     <list id="history" max="50"><text id="title"/></list>
//   </store>
//   <var><number id="page" default="1"/></var> each placement's variables, read and written by name
//                                             in its frontend script and read by name in its markup,
//                                             kept across lock screens
// A <fetch> in <var> declares a variable too, one that holds what it fetches (Source::variable); it is
// one of the component's sources, not one of these entries.
// A key holds what its entry declares, nothing else: a write of another type, or of a key no entry
// declares, is refused (IsEntryValue). A Store key and a Feed module never share an id.
struct Entry {
    // A map is a table by any keys of text (at most kMaxMapKey characters), each value of one kind,
    // as a list's items are: for what is kept by a name only known as it runs, a place's id say.
    enum class Kind { Number, Text, Toggle, List, Record, Map } kind = Kind::Number;
    std::wstring id;                // empty for a list's items when they are not records
    double min = -1e15, max = 1e15; // Number
    size_t length = 1000;           // Text: the most characters
    size_t items = 100;             // List, Map: the most items
    // List, Map: its items, records of these fields, or (one field without an id) values of that
    // type; Record: its fields.
    std::vector<Entry> fields;
    expr::Value fallback;           // its default as declared: nil when none (a list: empty)
};
constexpr size_t kMaxEntries = 64;       // keys one <store> declares
constexpr size_t kMaxVars = 16;          // variables one <var> declares, as many as a placement keeps
constexpr size_t kMaxEntryFields = 32;   // fields of one list's items or one record
constexpr size_t kMaxEntryText = 65536;  // the most characters a text may take (its `max`)
constexpr size_t kMaxEntryItems = 10000; // the most items a list or a map may take (its `max`)
constexpr size_t kMaxMapKey = 128;       // characters of a map's key
// Whether `value` is one `entry` takes: its type and every rule it declares. `why` says what is
// wrong, naming the place (Store.history[2].title).
bool IsEntryValue(const Entry &entry, const expr::Value &value, const std::wstring &where, std::wstring *why);
// The entry of `entries` whose id is `id`; null for none.
const Entry *FindEntry(const std::vector<Entry> &entries, std::wstring_view id);

// --- markup ---------------------------------------------------------------------------------

// A value written in markup: literal text, one expression, or text with expressions in it.
struct Attribute {
    enum class Kind { Literal, Expression, Template } kind = Kind::Literal;
    std::wstring name;
    std::wstring literal;                   // Literal
    int expression = -1;                    // Expression: into Component::expressions
    std::vector<std::wstring> texts;        // Template: the text around the expressions (one more)
    std::vector<int> expressions;           // Template
};

// on:press, bind:value, hover:opacity, pressed:scale, pending:opacity, transition:fade, in:rise,
// out:zoom; and for HTML elements class:name={...}, style:property={...} and extend:id={...}. `value.name`
// is what follows the colon.
struct Directive {
    enum class Kind { On, Bind, Hover, Pressed, Pending, Transition, In, Out, Class, Style, Extend } kind = Kind::On;
    Attribute value;
    bool hasValue = false;
};

struct Node {
    enum class Kind { Element, Text, If, Each, Const, Key } kind = Kind::Element;
    int line = 0;
    // Element
    std::wstring name;
    std::vector<Attribute> attributes;
    std::vector<Directive> directives;
    std::vector<Node> children;  // Element, Each and Key (the body)
    // Text: the words, with expressions between them (texts has one more than expressions)
    std::vector<std::wstring> texts;
    std::vector<int> expressions;
    // If: each condition with its body; `otherwise` is the {:else} body. Each: the {:else} body.
    std::vector<int> conditions;
    std::vector<std::vector<Node>> branches;
    std::vector<Node> otherwise;
    // Each: the list, and the names its body sees each item and its position (from 1) by.
    // Const: `item` is the name and `expression` its value.
    // Key ({#key value}...{/key}): `expression` is the value; when it changes, what the body holds is
    // new -- what was there goes out with its out: transitions, what is there comes in with its in:,
    // and its CSS animations start again -- as Svelte's {#key} does.
    int expression = -1;
    std::wstring item, index;

    const Attribute *Find(std::wstring_view attribute) const;
};

struct Script {
    std::wstring source;
    // The file's line the source's first line is on (the rest of the <script> line), so line N
    // of the script is line + N - 1 of the file.
    int line = 0;
    // The file it is written in: empty for component.alc itself, or one it imports ("feed.alc").
    std::wstring file;
};

// How a user may resize a <panel> on the theme page, as its `resize` says: scale it with its shape
// kept (the default), not at all, or also change its width and height apart (a free panel only;
// the markup reads them as panel.width and panel.height).
enum class Resize { Scale, None, Free };

// A <panel> as the theme page knows it: where it is and how large are the user's to set, whatever
// the component offers (Placement).
struct PanelInfo {
    Resize resize = Resize::Scale;
    std::wstring label;  // its `label`, when written as words
    // Its placement attributes written as plain values (anchor="center", size="6"), by name: what the
    // theme page shows of a panel the markup does not draw now, as one inside an {#if} that is false.
    std::map<std::wstring, std::wstring> written;
};

// A key the component takes (<permissions><keys key="space" action={...} description="..."/>):
// pressed while the lock screen is up, it does what `action` calls instead of waking the screen, but
// only one key press each time the screen comes up goes to any component; after that every key wakes
// it as before. `key` is as written: a letter a to z, a digit 0 to 9 (the row above the letters),
// space, enter, tab, backspace, delete, insert, home, end, pageup, pagedown, up, down, left, right,
// or f1 to f24 but f11. Esc, F11 and Fn always wake the screen, and no component takes the volume
// and media keys. What it calls is one of three, its arguments written out:
//   a built-in method (Component.nextPage())   `action`, the lock screen's action it stands for
//   a function of the frontend script (turn(1))   `function`, `args`, `script`
//   a function of the backend (Service.next())    `function`, `args`
struct KeyTake {
    std::wstring key;
    unsigned code = 0;  // its Windows virtual-key code (KeyCode)
    std::wstring action;
    std::wstring function;
    std::vector<expr::Value> args;
    bool script = false;
    std::wstring description;
};
constexpr size_t kMaxKeys = 8;  // keys one component takes

// The Windows virtual-key code of the key `name` names, as <keys key> writes it; 0 for a name that
// is not one, or a key no component may take.
unsigned KeyCode(std::wstring_view name);

// An address the component's backend may reach (<permissions><http .../> or <websocket .../>,
// netallow.h): an address pattern it names, or a Host module of its Feed whose address the person
// fills in.
struct Allow {
    std::wstring url;     // as written; empty for a Host module's
    std::wstring module;  // host={Feed.<id>}: the module's id; empty for a url
    std::wstring label;   // its description: what the address is for, in the author's words
    bool socket = false;  // <websocket>: for ws.connect, rather than <http> for fetch
};

// What else a component may do, as its <permissions> declares, each with the author's words for why:
//   <system allow="volume brightness"/>          System.setVolume, .stepVolume, .toggleMute (volume);
//                                                System.setBrightness, .stepBrightness (brightness)
//   <media allow="read cover play pause ..."/>   read: Media's fields but the cover; cover; and the
//                                                controls play, pause, toggle, next, previous, seek,
//                                                progress (setProgress, stepProgress, a slider)
//   <notifications allow="read"/>, <calendar allow="read"/>, <focus allow="read"/>, <user allow="picture"/>
// Nothing undeclared is there: the markup refuses to read or call it, and a script's call of it fails.
struct Permissions {
    bool volume = false, brightness = false;
    std::vector<std::wstring> media;  // the words <media allow> gives, in the order written
    bool notifications = false, calendar = false, focus = false, picture = false;
    // Each declaration's description, by its element's name (system, media, notifications ...).
    std::map<std::wstring, std::wstring> descriptions;
    bool Media(std::wstring_view word) const;
    // Whether the built-in method `callee` needs something declared here (System.setVolume does,
    // Screen.wake does not).
    static bool Needs(std::wstring_view callee);
};
constexpr size_t kMaxDescription = 200;  // characters of a permission's description
// --- what other programs may call (<namespace>) ---------------------------------------------
//
// What a program in a signed-in person's session may call of the component's backend, and the events
// the backend sends such programs (animelogon/channels.h); always text, both ways:
//   <namespace name="you.today">
//     <action name="set-tasks" handler={Service.setTasks} description="..."/>
//     <event name="ticked" description="..."/>
//   </namespace>
//   animelogon.exe call you.today set-tasks "<text>"   the handler gets the text and answers text, or
//                                                      nil and why; only while its backend runs, else
//                                                      the call says so at once
//   animelogon.exe listen you.today ticked             prints each text the backend sends with
//                                                      Events.ticked(text)
// A component has one namespace at most, and an installed component's is its own: another with the
// same name is not installed. Each action and event has a description, for the install confirmation.
struct Namespace {
    struct Action {
        std::wstring name;
        std::wstring handler;  // the backend's function, Service.<handler>
        std::wstring description;
    };
    struct Event {
        std::wstring name;  // a Lua name: the backend sends it as Events.<name>(text)
        std::wstring description;
    };
    std::wstring name;  // empty: the component has none
    std::vector<Action> actions;
    std::vector<Event> events;
    const Action *FindAction(std::wstring_view action) const;
    bool HasEvent(std::wstring_view event) const;
};
constexpr size_t kMaxNamespaceName = 64;  // characters of a namespace's name, its parts and dots
constexpr size_t kMaxActionName = 64;
constexpr size_t kMaxActions = 16;        // actions one namespace has
constexpr size_t kMaxEvents = 16;         // and events
// Whether `name` may name a namespace: parts of lowercase letters, digits and '-', each starting with
// a letter, joined by '.'; at most kMaxNamespaceName characters. For example you.today, todo.
bool IsNamespaceName(std::wstring_view name);
// Whether `name` may name an action: a lowercase letter, then lowercase letters, digits and '-'.
bool IsActionName(std::wstring_view name);

// --- what the backend tells the lock screen (<signal>) -------------------------------------------
//
// A one-time word from the component's backend to its frontend scripts on the lock screen, such as
// "synced" or "failed"; what is to last goes into the Store or the Feed instead.
//   <signal name="refresh" handler={onRefresh}/>
//   Signals.refresh(value[, instance])   in the backend: every placement's onRefresh(value), or the
//                                        one placement's (an entry of Instances, or its id)
// A signal not declared is not there: Signals.refresh is nil.
struct Signal {
    std::wstring name;     // a Lua name
    std::wstring handler;  // a function of the frontend script, by its name
};
constexpr size_t kMaxSignals = 32;

// --- what a component fetches (<fetch>) -----------------------------------------------------
//
// Data a component fetches without a script of its author's. AnimeLogon's own backend program fetches
// each while a signed-in person's lock screen is up -- never on the start-up screen -- from an address
// the component declares in <permissions>, through the same network process as a script's fetch:
//   <fetch id="wx" type="json" every="30m" url="https://...?lat={Settings.where.lat}" handler={onWeather}>
//     <header name="Authorization" value="Bearer {Secret.token}"/>
//   </fetch>
// Its id is no name of its own. The result goes where the component says:
//   handler={fn}   a function of the frontend script, which each placement calls with its own result:
//                  once its script's first run ends (with the result kept from before, if any), then
//                  each time a new one comes. It keeps what it needs in <var> or the Store.
//   in <var>       <var><fetch id="wx" .../></var> declares a variable, wx, that holds the result: the
//                  markup and the frontend script read it by name, nothing sets it, and it needs no
//                  script. It may have a handler too.
// One with neither is the backend script's, which reads it with Fetch.<id>.of(instance); without a
// backend script nothing would read it, and the file is refused.
// What a result is, by type:
//   json    the answer as Lua tables
//   text    the answer as text, cut to `max` characters (64 KB at most)
//   xml     the document as xml.decode gives it
//   rss     {title, link, items = {{title, link, date, summary, image}...}}, `max` items
//   ics     {name, events = {{summary, location, start, finish, allDay}...}}, the next `days` days and
//           `max` events, repeating events laid out
//   image   {picture, width, height}, the picture's longer side `size` pixels at most
// Fetch.<id> says how fetching went: `updated` (Unix seconds of the last success), `checked` (of the
// last try) and, while the last try failed, `error` (why); a failure leaves the result as it was. A
// fetch is made again once `every` has passed since it was last tried, also across lock screens. A
// result that does not fit the store's limits (componentdata.h) is a failed try.
//
// An address is an http:// or https:// address <permissions> declares, or a Feed <host> module's address
// and a path ({Feed.<host id>}/path, declared as <http host={Feed.<id>}>), or a Feed <secret> alone
// ({Secret.<id>}: a private link, checked where it is sent). After its host it may take:
//   {Settings.<id>} and {Settings.<id>.<field>}   the placement's setting (a place's lat, lon or id)
//   {Feed.<id>} and {Feed.<id>.<field>}           the value of a Feed module (a place's lat, lon, name)
//   {Secret.<id>}                                 a Feed secret, put in by the network process alone
// Values are percent-encoded in an address; a header's value takes them as they are. A fetch whose
// address or headers name a setting is made once for each different value among the placements on
// the screen and keeps each apart (SourceKey); each placement reads its own (StoreView), the backend
// one placement's with Fetch.<id>.of(instance).
//
// Inside, each lives in the store block under its id, as {value, updated, checked, error} -- or, made
// once per setting, as a table of those by SourceKey -- written by the backend alone.
enum class SourceKind { Json, Text, Xml, Rss, Ics, Image };

// A piece of a source's address or of a header's value.
struct SourcePart {
    enum class Kind { Text, Setting, Feed, Secret } kind = Kind::Text;
    std::wstring text;   // Text: the words; otherwise the setting's, module's or secret's id
    std::wstring field;  // Setting, Feed: a place's field, or empty
    // Feed: a <host> module's address starting the address, put in as it is (without a closing '/').
    bool origin = false;
};

// One <fetch>.
struct Source {
    SourceKind kind = SourceKind::Json;
    std::wstring id;
    std::wstring handler;   // a function of the frontend script, by its name; empty for none
    bool variable = false;  // written in <var>: the variable `id` holds its result
    std::wstring url;  // as written
    std::vector<SourcePart> address;
    std::vector<std::pair<std::wstring, std::vector<SourcePart>>> headers;  // name, value
    double every = 1800;  // seconds
    size_t items = 20;    // Rss: items kept; Ics: events kept
    size_t chars = 65536; // Text: characters kept
    int days = 7;         // Ics: the days ahead it keeps events of, from today
    int size = 512;       // Image: the picture's longer side at most, in pixels
};

constexpr size_t kMaxSources = 16;
constexpr size_t kMaxSourceHeaders = 8;
constexpr double kShortestEvery = 300;      // a fetch is made at most every 5 minutes
constexpr double kLongestEvery = 7 * 86400;
// The size a <fetch type="image"> picture, and a picture a backend makes (componentdata.h), may have.
constexpr int kMaxPictureSide = 1024;
constexpr int kDefaultPictureSide = 512;

// Whether the source's address or headers name a placement's setting.
bool UsesSettings(const Source &source);
// Which of the source's fetches a placement whose settings read `settings` (a table, SettingsTable) uses:
// 16 hex digits of a hash of what its settings put into the address and headers; empty when the
// source names no setting, and keeps a single entry under its id itself.
std::wstring SourceKey(const Source &source, const expr::Value &settings);
// The source's address and headers for a placement's `settings`, the component's `store` (for
// {Feed.*}) and its `secrets` filled in (id -> value, for {Secret.*}). False, with `why`, when a value
// it needs is not there (a Feed module or a secret not filled in) or is not one an address may take.
bool ExpandSource(const Source &source, const expr::Value &settings, const expr::Value &store,
                  const std::map<std::wstring, std::wstring> &secrets, std::wstring *url,
                  std::vector<std::pair<std::wstring, std::wstring>> *headers, std::wstring *why);
// The keys of each source that names a setting, for a placement's `settings`: (source id, key).
std::vector<std::pair<std::wstring, std::wstring>> SourceKeys(const std::vector<Source> &sources, const expr::Value &settings);
// The store block as a placement reads it: for each (source id, key) of `keys`, the entry under the
// id is its entry for that key (nil while there is none). `store` itself when `keys` is empty.
expr::Value StoreView(const expr::Value &store, const std::vector<std::pair<std::wstring, std::wstring>> &keys);

// <meta paused>: what the component does while the components' frame rate is "pause animation",
// which only energy saver may choose (settings.h render_component_fps_saver).
enum class Paused { None, Pause, BatteryRate };

// --- the component's words in other languages (<strings>, alctext.h) ---------------------------
//
//   <strings lang="en">
//     <string key="早上好">Good morning</string>
//     <string key="还有 {count} 天" one="{count} day to go">{count} days to go</string>
//   </strings>
// One table for each language, at the top of the file beside <settings>, or in a file it imports.
// A key is the text as the component writes it (or any name the author gives it); the body is its
// words in the table's language, trimmed, entities decoded; zero, one, two, few and many give the
// plural forms besides the body, which is "other".
struct StringEntry {
    std::wstring key;
    std::wstring text;  // the body: the form "other"
    // The other plural forms, by CLDR category (zero, one, two, few, many), as written.
    std::map<std::wstring, std::wstring> forms;
};

struct StringTable {
    std::wstring lang;  // a BCP 47 tag (alctext.h IsLanguageTag), as written
    std::vector<StringEntry> entries;  // in the order written
    std::map<std::wstring, size_t, std::less<>> index;  // each entry's place in `entries`, by its key
    // The entry for `key`; null for none.
    const StringEntry *Find(std::wstring_view key) const;
};

constexpr size_t kMaxStringTables = 32;  // tables of one component
constexpr size_t kMaxStrings = 2048;     // entries of one table
constexpr size_t kMaxStringText = 1000;  // characters of a key or of one form
constexpr size_t kMaxComponentDescription = 200;  // characters of <meta description>

struct Component {
    int format = 2;
    std::wstring name, author;
    // <meta lang>: the language the component is written in, a BCP 47 tag; empty when not said, which
    // only a component without <strings> may leave. <meta description>: what it is, in a sentence or
    // two of plain text (1 to kMaxComponentDescription characters); empty when not given.
    std::wstring lang, description;
    // Its <strings> tables, in the order written.
    std::vector<StringTable> strings;
    // <meta category>: which of the component library's kinds it is (components.h
    // kComponentCategories), as the author says; a word a later version may know, kept as written.
    // Empty when not said.
    std::wstring category;
    // <meta preview>: an image asset (IsImagePath) the component library shows for it, in place of
    // drawing it with its samples. Empty when not given.
    std::wstring preview;
    // <meta paused="none|pause|use-battery-fps">: none keeps the components' frame rate for the power
    // source (mains or battery), pause holds the whole component as it is, use-battery-fps moves at
    // the battery's. None when not said.
    Paused paused = Paused::None;
    // Every setting in the order written, those in groups and toggles too, each under its key.
    std::vector<Setting> settings;
    // Its groups and ready-made groups in the order written.
    std::vector<Group> groups;
    // Each <panel> of the markup in the order it is written, those in blocks too (PanelNodes):
    // the theme page's p1, p2 and so on. A panel an {#each} repeats is one of these.
    std::vector<PanelInfo> panels;
    // How many pages component.page steps through (<meta pages>), from 1.
    int pages = 1;
    // Its Feed modules (<feed>), in the order written.
    std::vector<FeedModule> feed;
    // What its Store holds (<store>) and its placements' variables (<var>), in the order written.
    std::vector<Entry> store, vars;
    // The addresses its backend may reach, in the order written (at most netallow::kMaxEntries).
    std::vector<Allow> network;
    // What else it may do (<permissions>).
    Permissions permissions;
    // What it fetches (<fetch>), in the order written.
    std::vector<Source> sources;
    // What other programs may call, and its events (<namespace>); its name empty when it has none.
    Namespace space;
    // What its backend may tell its frontend scripts (<signal>), in the order written.
    std::vector<Signal> signals;

    // The keys it takes, in the order written.
    std::vector<KeyTake> keys;
    std::optional<Script> backend, frontend;
    // The files it imports (<import file>), each once, in the order first read.
    std::vector<std::wstring> imports;
    std::vector<Node> markup;
    // The markup's sheet, from its <style> blocks (css.h), in the order written.
    css::Sheet sheet;
    std::vector<expr::Expression> expressions;
    // The frontend script's globals the markup reads (and a <slider> binds), in the order first
    // written: the screen keeps them as the script changes them.
    std::vector<std::wstring> variables;

    // The setting kept under the key `id` (Setting::id); null for none.
    const Setting *FindSetting(std::wstring_view id) const;
    const Group *FindGroup(std::wstring_view id) const;
};

// What a placement whose kept values are `values` has in effect for `setting`: its own value when it
// keeps one the setting takes, else -- for a setting that follows another (default={Settings...}) --
// that setting's value in effect when this one takes it, else the setting's default. The material of a plate
// for which the placement keeps none is the theme's, where it has one (skin::kThemeMaterial).
std::wstring EffectiveText(const Component &component, const std::map<std::wstring, std::wstring> &values, const Setting &setting);
// Whether what `setting` has in effect is the material of the theme's plates: it is the `fill` of a <backdrop/> that
// is a plate, no glow, with nothing kept for it, and the theme has a material.
bool FollowsTheme(const Component &component, const std::map<std::wstring, std::wstring> &values, const Setting &setting);
// The table expressions read as Settings for such a placement: each setting at the top level by its
// id, each group as a table of its settings by their own ids, every value as EffectiveText says -- but
// for the colours that the ink of a plate's material takes the place of (Recolored).
expr::Value SettingsTable(const Component &component, const std::map<std::wstring, std::wstring> &values);
// The values of a ready-made group in effect, by the attribute each is written as (PresetAttribute): its
// settings', and those the person is not offered (Group::fixed).
std::vector<std::pair<std::wstring, std::wstring>> ReadyMadeValues(const Component &component, const std::map<std::wstring, std::wstring> &values,
                                                                   const Group &group);
// Whether the switch a ready-made group's row has is on; true for one without.
bool ReadyMadeOn(const Component &component, const std::map<std::wstring, std::wstring> &values, const Group &group);
// While a <backdrop recolors={Settings.color}> shows a plate whose material asks for an ink of its own
// (material::Material::ink), as the light one does: the colours read as that ink instead, by key, each with
// the ink. They are the setting it names and every other <color> with the same value, but for those of a
// ready-made shadow, reflection, text effects and backdrop.
std::map<std::wstring, std::wstring> Recolored(const Component &component, const std::map<std::wstring, std::wstring> &values);
// The library ids the <picture> settings of a placement hold, as its Settings table (SettingsTable)
// has them, in the order the settings are written; each once.
std::vector<std::wstring> PicturesOf(const Component &component, const expr::Value &settings);

// Whether the component has a backend to run: a script of its own, <fetch>es, or both (one
// process runs them together).
inline bool HasBackend(const Component &component) { return component.backend.has_value() || !component.sources.empty(); }

// --- the built-in methods ----------------------------------------------------------------------
//
// What a component asks the lock screen to do is a method of one of AnimeLogon's objects, called from
// a button (on:press={Media.pause()}), a key (<keys action={...}>) or the frontend script
// (Media.pause()):
//   Screen.wake()
//   Component.nextPage(), .previousPage(), .setPage(n)                     n from 1 to <meta pages>
//   System.setVolume(v), .stepVolume(d), .toggleMute(), .setBrightness(v), .stepBrightness(d)
//   Media.play(), .pause(), .toggle(), .next(), .previous(), .seek(seconds), .setProgress(v), .stepProgress(d)
//   Wallpaper.setVolume(v), .stepVolume(d), .toggleMute()
// None of them chooses what the screen shows -- another theme, or the wallpaper held still: which
// theme is up is AnimeLogon's to say (the settings, the rotation), not a component's.
// A level v is from 0 to 1 and a step d from -1 to 1 (not 0), as the values the markup reads; seek
// moves -3600 to 3600 seconds (not 0). Each stands for one of the lock screen's actions (IsAction),
// which is what the screen carries out: Media.pause() is media.pause, System.setVolume(0.4) is
// system.volume.set:40.
// Whether `callee` names a built-in method.
bool IsMethod(std::wstring_view callee);
// Every built-in method, as Object.method.
std::vector<std::wstring> MethodNames();
// How many arguments the method `callee` takes (0 or 1); -1 for no method.
int MethodArgs(std::wstring_view callee);
// The action the method `callee` with `args` stands for, for a component of `pages` pages; false when
// the arguments are not ones it takes.
bool MethodAction(const std::wstring &callee, const std::vector<expr::Value> &args, int pages, std::wstring *action);
// Whether `component` may call the method `callee`: what <permissions> must declare for it is
// declared (Screen, Component and Wallpaper need nothing). `why` names what to declare.
bool MayCall(const Component &component, std::wstring_view callee, std::wstring *why);
// Whether `component` may have the lock screen carry out `action` for its frontend script: one of the
// screen's actions whose method it may call.
bool MayAct(const Component &component, const std::wstring &action);
// The family of an action: what comes before its ':' (the whole action when it has none).
std::wstring ActionFamily(const std::wstring &action);
// The parts of AnimeLogon's data a frontend script reads, each a global of its own: Battery, Power,
// System, Network, Keyboard and Wallpaper always, Media when <media allow> says read or cover (the
// cover only then), User when <user allow="picture">; none without a frontend script.
std::vector<std::wstring> ScriptData(const Component &component);
// Those parts, in that order.
const std::vector<std::wstring> &DataParts();
// What a <slider> bound to a frontend script's variable asks for (press.h writes it as for any bound
// value): `name`.set:N, N percent of 0..1, or `name`.step:+N / -N. True when `action` is one, with the
// variable's name and the value it comes to from `current` (0 when that is not a number), 0..1.
bool ScriptBind(const std::wstring &action, const expr::Value &current, std::wstring *name, double *value);

// An action a <button> may name for a press, a long press or the wheel, of those AnimeLogon carries
// out on the lock screen: wake; component.page.next, .previous and .set:N (1 to `pages`); the
// system actions (SystemAction); the media actions (MediaAction); and the wallpaper actions
// (WallpaperAction).
bool IsAction(const std::wstring &action, int pages);

// What the lock screen does to the machine for a component: system.volume.step:+N or -N and
// .set:N, system.mute.toggle, and system.brightness.step:+N or -N and .set:N. N is in percent: a step
// from 1 to 100, a level from 0 to 100, written without leading zeros. Turning the displays off is not
// one: a component cannot do it.
struct SystemAction {
    enum class What { Volume, Mute, Brightness } what = What::Volume;
    enum class How { Step, Set, Toggle } how = How::Toggle;
    int amount = 0;  // Step: -100..100, never 0; Set: 0..100
};
bool ParseSystemAction(const std::wstring &action, SystemAction *out);

// What the lock screen asks the signed-in person's own session to do with what plays there, while
// their computer is locked: media.toggle, .play, .pause, .next and .previous; media.seek:+N or -N,
// N seconds from 1 to 3600 back or on; and media.progress.set:N (to N percent of the track, 0 to
// 100) and .step:+N or -N (by N percent, 1 to 100).
struct MediaAction {
    enum class What { Toggle, Play, Pause, Next, Previous, Seek, Progress } what = What::Toggle;
    int amount = 0;         // Seek: seconds, never 0; Progress: percent
    bool relative = false;  // Progress: a step rather than a place
};
bool ParseMediaAction(const std::wstring &action, MediaAction *out);
// Of media actions asked one after another and not yet carried out, which to carry out, by index:
// all of them, but a play or pause that a later play or pause makes moot. A toggle is kept: two of
// them undo each other only if both are carried out.
std::vector<size_t> MediaActionsToCarry(const std::vector<MediaAction> &asked);
// Where a seek or progress action takes playback that is at `position` seconds of a track
// `duration` seconds long (0: not known), in seconds; -1 when it moves nothing: another action, or
// a progress action on a track of no known length.
double SeekTo(const MediaAction &action, double position, double duration);

// What the lock screen does to its own wallpaper's music for a component, for as long as it is up:
// wallpaper.volume.step:+N or -N and .set:N, its level in percent of what the theme and the settings
// give it, and wallpaper.mute.toggle. A component never holds the wallpaper still.
struct WallpaperAction {
    enum class What { Volume, Mute } what = What::Mute;
    bool set = false;  // Volume: a level to set rather than a step
    int amount = 0;    // Volume: a step's -100..100, never 0; a level's 0..100
};
bool ParseWallpaperAction(const std::wstring &action, WallpaperAction *out);

// A value a <slider> may set with bind:value: System.volume, System.brightness, Media.progress or
// Wallpaper.volume, each from 0 to 1. Its slider sets it with the value's .set:N and .step:+N/-N actions.
// A component with a frontend script may also bind one of the script's variables, written as its
// name alone (bind:value={level}): the slider sets it from 0 to 1 (ScriptBind).
bool IsBindable(const std::wstring &path);
// The name the lock screen's actions give a value IsBindable takes: system.volume for System.volume,
// to which a slider adds .set:N or .step:+N (press.h). Anything else as it is.
std::wstring BoundAction(const std::wstring &path);
// The page an action leads to from `page`, of `pages`; `page` itself for any other action. Next
// and previous go round.
int PageAfter(const std::wstring &action, int page, int pages);

// The <panel> elements of a markup in the order they are written, also those inside blocks.
std::vector<const Node *> PanelNodes(const std::vector<Node> &markup);

// The values a user may give a component's panels on the theme page: p<n>.anchor, .offset-x,
// .offset-y, .margin, .rotate, .rotate-x, .rotate-y, .perspective, .plane, .reflection-plane, .delay and .pin, .size unless the panel says
// resize="none", and .width and .height where it says resize="free"; n counts the panels from 1
// as Component::panels does. True when `key` is one, with the panel's place in `panels` (from 0) and the
// attribute.
bool IsPlacement(const Component &component, const std::wstring &key, size_t *panel = nullptr,
                 std::wstring *attribute = nullptr);

// --- assets ---------------------------------------------------------------------------------

// Whether `name`, one part of a path, with or without an extension, is a name Windows keeps for a
// device: con, prn, aux, nul, com1 to com9 or lpt1 to lpt9, in any case (con.alc, NUL, Com1.png).
// Windows 10 opens the device for a file so named, so no file a component or a package carries has
// one.
bool IsDeviceName(std::wstring_view name);
// The first part of `path`, split at '/', that IsDeviceName, as written; empty when there is none.
std::wstring DeviceNameIn(std::wstring_view path);
// What to say of a path that has one: "con is a name Windows keeps for a device"; empty otherwise.
std::wstring DeviceNameReason(std::wstring_view path);

// The files a component brings: its assets\ folder, named in markup by a path such as
// assets/icons/sun.png -- "assets/", then names of letters, digits, '.', '_' and '-' joined by '/',
// never "." or "..", none a device's name (IsDeviceName), 200 characters at most -- an image
// (IsImagePath) or a sound (IsSoundPath).
bool IsAssetPath(const std::wstring &path);
// An image it may show: ending .png, .jpg, .jpeg, .webp, .bmp, .gif or .svg, or .json, a Lottie
// animation (IsLottiePath).
bool IsImagePath(const std::wstring &path);
// A Lottie animation it may show: an image path ending .json. Its import draws it frame by frame in
// the sandboxed renderer, so that what is kept is frames like an animated GIF's.
bool IsLottiePath(const std::wstring &path);
// A sound it may play: ending .wav, .mp3, .m4a, .aac, .flac or .wma -- whatever Windows decodes.
bool IsSoundPath(const std::wstring &path);
constexpr int kMaxImageSide = 2048;  // pixels, the longer side of a component's image once imported
// Where the import keeps an asset's pixels in the component's folder, as a canonical bitmap with
// its transparency (bitmap.h): images\<the path after assets/>.bmp.
std::wstring ImageFile(const std::wstring &componentDir, const std::wstring &asset);
// An animated image (a GIF, APNG or WebP of more than one frame, or a Lottie animation) keeps its
// first frame there and the others beside it, images\<path>.<n>.bmp for frame n from 1, with how
// long each frame shows in images\<path>.frames: one whole number of milliseconds per line, the
// first frame's first.
constexpr size_t kMaxFrames = 256;
// The most pixels an animated image's frames may have together once decoded; the import makes its
// frames smaller to fit.
constexpr size_t kMaxAnimatedPixels = 24u * 1024 * 1024;
std::wstring FrameFile(const std::wstring &componentDir, const std::wstring &asset, size_t index);
std::wstring DelaysFile(const std::wstring &componentDir, const std::wstring &asset);
constexpr size_t kMaxDelaysBytes = 4096;
// The delays as a DelaysFile holds them: 2 to kMaxFrames lines, each 10 to 60000 written in digits
// alone, every line ending in '\n'; false for anything else.
bool ParseDelays(std::string_view text, std::vector<int> *out);
std::string WriteDelays(const std::vector<int> &delays);
// The named parts of an animated image (a Lottie animation's markers) beside its frames, in
// images\<path>.segments: one line per part, "<first> <last> <name>\n", the first and last of its
// frames counted from 0 as the import keeps them.
struct Segment {
    std::wstring name;
    size_t first = 0, last = 0;
};
constexpr size_t kMaxSegments = 64;
constexpr size_t kMaxSegmentName = 64;  // characters
constexpr size_t kMaxSegmentsBytes = 8192;
std::wstring SegmentsFile(const std::wstring &componentDir, const std::wstring &asset);
// Whether `name` may name a part: 1 to kMaxSegmentName characters, none of them a control character,
// not starting or ending with a space.
bool IsSegmentName(const std::wstring &name);
// The parts as a SegmentsFile holds them: 1 to kMaxSegments lines, numbers in digits without a
// leading zero, first <= last < `frames` (the image's frame count), names IsSegmentName and each
// once, valid UTF-8, every line ending in '\n'; false for anything else.
bool ParseSegments(std::string_view text, size_t frames, std::vector<Segment> *out);
std::string WriteSegments(const std::vector<Segment> &segments);
// Whether `name`, under a component's images\ folder with '/' between names, is one of the files
// an import writes there: an image, a further frame, the delays of an animated one, or its parts.
enum class ImagePart { None, Image, Frame, Delays, Segments };
ImagePart ImagePartOf(const std::wstring &name);
// How large the markup draws the image `asset` at most, in percent of the display's height: an
// <image>'s size (or width, when wider) in em times its panel's size, as written. An <image> whose
// src is computed may show any asset and counts for each; a size that is computed counts as 1 em, a
// panel size that is computed as 10. 0 when nothing shows it. Its import draws a Lottie animation
// from this, as large as a 4K display needs.
float ImageShare(const Component &component, const std::wstring &asset);
// The longest a component's sound may play, in seconds.
constexpr double kMaxSoundSeconds = 10.0;
// Where the import keeps a sound asset's samples in the component's folder: sounds\<the path after
// assets/>.wav, decoded whole to 48 kHz 16-bit stereo (wallpaper.h CanonicalWav).
std::wstring SoundFile(const std::wstring &componentDir, const std::wstring &asset);
// Whether `name`, with '/' between names, is such a file: sounds/<a sound's path after assets/>.wav.
bool IsSoundFile(const std::wstring &name);

// The data that are pictures: media.cover, the cover of what plays, and user.picture, the signed-in
// person's account picture. Expressions read each as "<name>#<16 hex digits>" -- the name and the
// picture's id (data::Picture::id) -- while there is such a picture, and as nil otherwise, so that
// `{#if media.cover}` and `src={media.cover or "assets/note.svg"}` work. An <image>'s src takes
// that value as it takes an asset path, and the renderer draws the pixels the data carries; written
// out in the markup it is refused, as any src that is not an asset is.
// A picture a component's backend made (picture(), a <fetch type="image">) is a value of its store,
// "picture#<16 hex digits>" (the name "picture"): the service keeps its pixels beside the store
// (componentdata.h), and the screen draws them for the component whose store holds it.
// A picture the person chose for a <picture> setting is "file#<64 hex digits>" (the name "file"), its
// library id (files.h): the screen reads its pixels from the library for the placement whose setting
// names it. kSamplePicture, "file#sample", is the picture the component library's card and the theme
// page's stage show for a <picture> setting with none chosen (Moment::samples); nothing else has it.
// Scripts see these values as strings and nothing more: no script is ever given a data picture's pixels.
bool IsDataPicture(const std::wstring &value, std::wstring *name = nullptr);
constexpr const wchar_t *kSamplePicture = L"file#sample";
// The value a data picture is read as, for `name` (media.cover, user.picture) and the picture's id.
std::wstring DataPictureValue(const std::wstring &name, uint64_t id);

// The root names markup may read as AnimeLogon's own objects: data (Time, Battery, Media ...), the
// placement's Settings, the Feed and the Store, the backend (Service.ready; Service.name(...) in
// handlers) and Component. Each is a reserved name (IsReserved).
const std::vector<std::wstring> &DataRoots();
// The names reserved in format 2 (the version <meta format> gives): AnimeLogon's objects and the
// functions it gives the scripts. A script may not set a global of one of these names, nor a block
// in the markup name its item so; every other name, whatever its case, is the author's.
const std::vector<std::wstring> &ReservedNames();
bool IsReserved(std::wstring_view name);
// For an editor (the parser's schema): the elements markup written with HTML elements may hold, as
// HTML and SVG name them; the attributes a panel (a top-level <div>) takes of its own; the elements
// that take pointer events, and those events.
std::vector<std::wstring> MarkupElements();
std::vector<std::wstring> PanelAttributes();
std::vector<std::wstring> PointerElements();
std::vector<std::wstring> PointerEvents();
// A store block (componentdata.h) as the markup and the scripts read it: `feed`, the keys the
// component's Feed modules fill (by module id), and `store`, the keys its <store> declares and those
// its sources keep. A declared key the block does not hold, or holds as something its entry no longer
// takes (the component changed), reads as its default; a key nothing declares any more is left out.
// Both tables.
void SplitStore(const Component &component, const expr::Value &block, expr::Value *feed, expr::Value *store);
// What the component's <fetch>es hold in a placement's view of the store block (StoreView): `results`
// by id, each its value; `status` by id, each {updated, checked, error}. A fetch made once per setting
// whose entry was not picked out (a backend's view) has neither.
void FetchView(const Component &component, const expr::Value &block, expr::Value *results, expr::Value *status);
// The <fetch> called `id`, or null.
const Source *FindSource(const Component &component, std::wstring_view id);
// The variables of a placement as it starts: each of the component's <var> entries as `kept` holds
// it (a table by name, what was kept last time), or its default where that is nothing or not a
// value the entry takes. A table.
expr::Value VarsOf(const Component &component, const expr::Value &kept);

// The files a component.alc imports (<import file="feed.alc"/>), by name: the file's bytes, or
// false, with `why`, when it cannot be read.
using Imports = std::function<bool(const std::wstring &name, std::string *utf8, std::wstring *why)>;
// Whether `name` is one an import names: a file beside component.alc, 1 to 60 lowercase letters,
// digits, - and _, then .alc; never component.alc itself, nor a device's name (IsDeviceName).
bool IsImportName(const std::wstring &name);
// The files beside component.alc in `dir`; with `trusted`, only administrators' (secure.h).
Imports ImportsFrom(const std::wstring &dir, bool trusted);

// Where component.alc went wrong, for an editor to mark: the file (empty for component.alc itself,
// "feed.alc" for a file it imports), the line and the column there (from 1; the column counts UTF-16
// code units, as editors do; 0 when not known), and what went wrong, without the place. `unknown`
// when it is an element, attribute, setting, function or property this version does not know, which a
// later one may: the component is then perhaps not wrong but newer.
struct ParseFailure {
    std::wstring file;
    int line = 0, column = 0;
    std::wstring message;
    bool unknown = false;
};

// Where something is written: `file` empty for component.alc itself, or one it imports; line and
// column from 1, 0 when not known.
struct WrittenAt {
    std::wstring file;
    int line = 0, column = 0;
};

// What a component's files say that Component does not keep.
struct Written {
    std::vector<WrittenAt> expressions;  // where each of Component::expressions starts, at its '{'
    // Where each line of the text read is from, every import in place: line N, as Node::line and
    // css::Declaration::line count them, is lines[N - 1]. No column.
    std::vector<WrittenAt> lines;
    // Each <number> setting by its key: where it is, and which of its range it writes.
    struct Number {
        WrittenAt at;
        bool min = false, max = false, step = false;
    };
    std::map<std::wstring, Number> numbers;
};

// Reads component.alc. On failure `error` says what and on which line: "line 12: ..." for
// component.alc itself, "feed.alc:12: ..." for a file it imports. Each <import file="x.alc"/> is
// that file's text in its place, read with `imports` (none given: an import is refused); a file
// imported holds whole elements, nests at most kMaxImportDepth deep and never imports itself, and
// component.alc and every file it imports hold at most kMaxBytes together. `expanded` gets the
// text as read, every import in place, as UTF-8: what a sandbox reads again without the files.
// `failure` gets the place apart from the words, with its column. `written` gets where what was read
// stands in the files, for what is said of it afterwards.
bool Parse(std::string_view utf8, Component *out, std::wstring *error, const Imports &imports = {}, std::string *expanded = nullptr,
           ParseFailure *failure = nullptr, Written *written = nullptr);

}  // namespace animelogon::alc
