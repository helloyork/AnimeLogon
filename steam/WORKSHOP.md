# Steam Workshop items

What an item of AnimeLogon's Steam Workshop is: the files it holds, the fields Steam keeps for it, and
its tags. The settings app's publishing makes items this way, and its library and Discover page read
them this way. How the settings app talks to Steam is in [PROTOCOL.md](PROTOCOL.md).

Anyone who owns the app can upload any files as an item without the settings app. So an item's folder
is read like any file from a stranger: what does not follow this page is shown as unreadable and
cannot be installed, and what does is checked again by the importer of its kind.

## Kinds

| Kind | Package | Goes to |
|---|---|---|
| Theme | `theme.altheme` | The theme library |
| Component | `component.alcomp` | The component library |

An item is one of the two and stays it. There are no items for:

- **plug-ins**: a plug-in's program runs as SYSTEM, so it is only ever installed from a file the person
  chose themselves, behind a warning of its own;
- **themes a plug-in draws**: they show nothing without the plug-in;
- **scenes**: the importer does not take them.

An update of a component takes the place of the version installed before it, so the themes that show that
one show it, and it keeps that one's data: what was filled in for it, its keys, what its scripts keep. A
value that the new version does not take is left out.

## Files

An item's folder holds:

```
workshop.json       what the item is
theme.altheme       the package of its kind, by this name (or component.alcomp)
preview.jpg         its preview picture: preview.jpg, preview.png or preview.gif, under 1 MB
```

Other files are passed over.

### workshop.json

UTF-8 JSON, one object of at most 128 KB. The settings app writes it when publishing; nobody writes it
by hand.

```json
{
  "workshop": 1,
  "kind": "theme",
  "title": "夜樱 Night Sakura",
  "description": "[b]Cherry blossoms[/b] falling over a lantern-lit street.",
  "preview": "preview.jpg",
  "tags": ["Theme", "Video", "Landscape", "4K", "Sound", "Everyone"],
  "descriptors": [],
  "app": "1.3.0"
}
```

| Member | |
|---|---|
| `workshop` | The version of this layout: 1. An item with a later one needs a newer AnimeLogon. |
| `kind` | `theme` or `component`. Any other word is a kind from a newer AnimeLogon. |
| `title` | 1 to 128 bytes of UTF-8, on one line. |
| `description` | Up to 7999 bytes of UTF-8, with Steam's BBCode markup; `""` for none. |
| `preview` | The preview picture's name in the folder; `""` for none, as when an update kept the one on Steam. |
| `tags` | Every tag the item was published with, at most 32. See "Tags". |
| `descriptors` | Its content descriptors, by the names in PROTOCOL.md. See "Age rating". |
| `app` | The AnimeLogon version that published it. |

Every member is required; members not listed are passed over.

The title, description, tags and descriptors are Steam's fields, copied here so that the library can
show a downloaded item when Steam is not running. When Steam says something else, Steam is right: the
author may have changed it on the item's page since, and Valve or the Workshop's moderators may have
changed its tags.

The item's id is not in the file: the folder's name is the id, and the file is written before a new
item has one. Neither is the author: Steam says whose item it is, and the package says who made what
is in it.

## Fields on Steam

| Field | From |
|---|---|
| Title, description | The author. A new item starts with the theme's or component's own name. |
| Preview | Square, as Steam shows it: the theme as a square logon screen shows it, or a component's own preview picture. Or a picture or GIF the author chose, in any proportions; an update keeps the one the item has unless another is chosen. |
| Visibility | The author: public, friends only, unlisted or private. |
| Tags | The theme or component itself, but for the genre and the age rating. |
| Content descriptors | The author's answers to the two questions of "Age rating". |
| Change note | The author, with each update. |
| Content | The folder above. |

Steam's metadata, key-value tags, dependencies and required versions are not used.

**Publishing again.** The settings app remembers which theme or component of the person's became which
item, also when it is renamed, and updates that item. On another computer, or when that record is gone, the author picks the
item from those their account published (`published` in PROTOCOL.md). A component's new version is
imported as another component, so the one item of the account's that has its name is offered for it.
An Editor project keeps its item in its own folder, so that a copy of the folder on another computer updates
the same item. A copy opened on the computer that has the first project is a project of its own: publishing it
for the first time asks whether it becomes a new item or updates the first one's.

**Without uploading.** The title, description, preview, genre and visibility, and the age rating by
answering its two questions again, can also be changed on an item that keeps its files, whether or not its
theme is on the computer. Its other tags stay, as they say what is in the files, and so does its
workshop.json. An item its author deletes is gone from the Workshop; the theme it was made from stays.

**What can be published.** A theme that came with AnimeLogon, that was installed from someone else's
item, or that credits the Workshop item its wallpaper was imported from cannot be. Neither can a component that
came with AnimeLogon, with a theme or a plug-in, or from someone else's item, or one in format 1, which has
no package of its own. An Editor project is published as the theme it is built as, with its layers, its fonts
and the values its author chose, without that theme being in their library. A theme or project whose wallpaper
is a scene cannot be published while the settings app takes no scenes from others.

## Tags

Every tag is listed in [`tags.json`](tags.json), in English, in seven groups. That one list is what
the settings app filters by, what publishing sets, and what the Workshop's tags are set up from in
Steamworks. Adding a tag means adding it there, in Steamworks, and to `res/locales` as
`steam.tag.<the tag in lowercase, spaces as underscores>`, which is how the settings app shows it:
`Custom components` is `steam.tag.custom_components`.

A tag is never renamed or taken away: items published with it would no longer be found. Steam keeps
tags without their groups, so no tag is in two.

| Group | For | Which |
|---|---|---|
| `kind` | all | Exactly one. |
| `type` | themes | The wallpaper: `Video`, `Picture`, `Web` or `Scene`. None for a theme without a wallpaper. Discover offers `Scene` only while the settings app takes scenes. |
| `genre` | themes | Exactly one, chosen by the author. |
| `category` | components | Exactly one, by the component's `<meta category>`; `Uncategorized` without one. |
| `resolution` | themes | By a video's or picture's shorter side: `1080p` from 1080 pixels, `1440p` from 1440, `4K` from 2160; none below 1080. `Ultrawide` as well when it is at least 2.2 times as wide as it is high, `Portrait` when it is higher than wide. A scene, drawn at the display's resolution, has only `Ultrawide` or `Portrait`, by its stage. A web wallpaper is `Dynamic resolution`. |
| `content` | themes | `Sound`: it plays sound on the logon screen, its wallpaper's or music; a web wallpaper's own sound, which cannot be told beforehand, does not count. `Greeting`: it brings a greeting. `Components`: it shows components. `Custom components`: its package carries components of its own, not only the built-in ones. `Customizable`: its web wallpaper or scene has settings. |
| `rating` | all | Exactly one. See "Age rating". |

Tags are matched as they are written, so items are published with these spellings only.

## Age rating

The logon screen is seen by anyone near the computer, so every item is rated, and the settings app
shows only `Everyone` until the person asks for more.

The author does not pick the rating. They answer two questions, and the stricter answer decides:

| Sexual content | Violence | Rating | Content descriptors |
|---|---|---|---|
| None | None | `Everyone` | none |
| Suggestive | Mild | `Questionable` | none |
| Nudity | | `Mature` | `nuditySexual` |
| Explicit | | `Mature` | `adultOnlySexual` |
| | Severe, or gore | `Mature` | `violenceGore` |

An item is read by its strictest rating tag. One without a rating tag counts as `Mature`, and so does
one with a content descriptor, whatever its tags say.
