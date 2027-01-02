# Changelog

What changed in each release of AnimeLogon, newest first. The setup programs are on
[Releases](https://github.com/helloyork/AnimeLogon/releases).

[中文](CHANGELOG.zh-CN.md)

## Unreleased

Changes merged into the develop branch for the next release.

### Lock screen

- **Use the same sign-in background for all accounts** (Settings › General, off by default): on some PCs, the sign-in screen shows Windows’ default blue picture right after startup instead of the theme’s. If yours does, turn this on and restart. The sign-in screen then shows the theme’s picture for every account.

- **Press Esc on the password screen to return to the lock screen** (Settings › Lock screen, off by default): if you wake the lock screen by accident, Esc brings it back at once. It works with plug-in themes too.
- When the lock screen comes back over the password screen, by Esc or after the time you set, it plays the theme's wake transition backwards: fading in, shrinking into place or sliding down.

### Fixed

- The Lottie animations of scenes and components are read with the security fixes ThorVG has published since 1.1.4, ahead of its next release.

### For creators

- `alc check`, `alc dev` and the language server draw a component's Lottie animations in the sandboxed renderer, as importing the component does. Before, `parser.exe` read them itself.
- The VS Code extension checks nothing on its own in a workspace you have not trusted (Restricted Mode): no check when a file is opened or saved, and no language server. Its commands still work, and trusting the workspace turns the checks on.
- Released versions of alc are signed from the next one on. A signed alc updates itself (`alc update`) only to a file whose signature Windows trusts and that comes from the same publisher. When it refuses a download, install alc again with `install.ps1`.

## 1.5.3

Released 2026-12-31 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.5.3)

### Components

- **Now playing** no longer leaves an empty line for what is switched off. With **Playback icon**, **Progress bar** and **Playback time** off, the title and artist sat higher while a player that reports its position was playing; with **Artist** and **Album** off, the title sat higher too.

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.0 or later. Your themes, wallpapers and settings are kept. If you are upgrading from 1.5.1 or earlier, also read the upgrade notes of the versions below.

### Known issues

- Windows may still show "Windows protected your PC" while few people have downloaded this release. Select **More info › Run anyway**.
- HDR videos, and videos at 120 frames a second, have been tried only on an NVIDIA graphics card.
- Importing a video that has to be converted can, on rare occasions, stop with an error; importing it again works.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper, a 4K animated picture with many effects or a theme with many components may fall short of the frame rate set; lower the quality of animated pictures, try a 1080p video, or use fewer components.
- On a 4K display with a modest GPU, a component that fills the screen, such as a large **Ring spectrum**, can still lower the frame rate; make it smaller or lower its glow.
- The ARM64 version has run only in a virtual machine.

## 1.5.2

Released 2026-12-29 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.5.2)

### Components

- A component can be pinned to a corner, a side or the center of the screen: **Anchor**, under **Coordinates › More…** on the component's page. Its distance from there then goes by the screen's height, so a row of components from a corner keeps its spacing on screens of any shape. The default, **Auto**, places components as before. A theme with a pinned component needs AnimeLogon 1.5.2 or later.
- For component authors: panels take the attribute `pin`, with which `margin` and `offset-x` are in percent of the screen's height. In `theme.xml`, a theme that sets `p1.pin` says `format="6"`.

### Name

- AnimeLogon is now also presented as "AnimeLogon: Lock Screen Engine", in Chinese AnimeLogon：锁屏引擎. The Chinese name is reserved on the same terms as the AnimeLogon name ([Name and logo](documentation/licenses.md#name-and-logo)). The name shown in the program is unchanged.

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.0 or later. Your themes, wallpapers and settings are kept. If you are upgrading from 1.5.0 or earlier, also read the upgrade notes of the versions below.
2. **Themes with pinned components need 1.5.2**: AnimeLogon 1.5.1 and earlier do not import a theme with a component pinned to an anchor, and say that a newer version is needed. Before you share such a theme with someone on an earlier version, set its components' **Anchor** back to **Auto**. Themes without pinned components are not affected.

### Known issues

- Windows may still show "Windows protected your PC" while few people have downloaded this release. Select **More info › Run anyway**.
- HDR videos, and videos at 120 frames a second, have been tried only on an NVIDIA graphics card.
- Importing a video that has to be converted can, on rare occasions, stop with an error; importing it again works.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper, a 4K animated picture with many effects or a theme with many components may fall short of the frame rate set; lower the quality of animated pictures, try a 1080p video, or use fewer components.
- On a 4K display with a modest GPU, a component that fills the screen, such as a large **Ring spectrum**, can still lower the frame rate; make it smaller or lower its glow.
- The ARM64 version has run only in a virtual machine.

## 1.5.1

Released 2026-12-25 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.5.1)

### Importing

- The format 2 components in one theme package can come to at most 1 GB in total once their pictures and sounds are decoded. A package with more, like a component of more than 512 MB, is refused with a message that says so as soon as the limit is reached.
- Stopping the import of a theme package takes effect while its components, pictures and sounds are read. Before, all of them were read first.
- Files left on the drive by an import that was cut short, for example when the computer lost power, are removed when the settings window opens, once they are a day old.

### The Editor

- Building a project in the Editor that brings components not in the library now shows what they are allowed to do before installing them, as importing a theme does.
- Building a project in the Editor now replaces only a theme built on this computer from that project. Projects opened on this computer before this update build as before. For one that was not, for example one copied from another computer, kept on a drive that is not connected or in a network folder (`\\server\...`), the theme it names from an earlier build stays in the library, as it is, beside the new one.
- When the theme a project was last built as was built in another folder, for example before the project was moved, building it asks whether to replace that theme or keep both.
- Publishing a project selects the Workshop item to update only when that item was published on this computer from that project, in the folder it is in now, or from a theme built from it there. Otherwise, for example the first time after a project is moved, you choose between that item and a new one.
- A project whose pictures and masks take more than 1024 MB of video memory can be opened and made smaller; its wallpaper does not move in the Editor until they fit.
- Exporting, building or publishing a project is refused when one of its files is a link to a file elsewhere, and the message names it. An exported theme is read back before it replaces an existing file, so exporting takes longer.
- The Editor no longer opens a project whose folder contains a symbolic link or a junction among the project's own files and folders, for example a `pixels` folder kept on another drive; the message names it. Move the files back into the project folder, or keep the whole project folder on the other drive. The project folder itself can still be a link.

### Fixed

- A theme with a slash in its name, such as “AC/DC”, can now be imported from a theme package that brings its own music. So can one whose music or greeting sounds have names with a slash.
- When there is not enough memory to finish an import, it fails with a message that says so. Before, AnimeLogon closed.
- When the window's page is loaded again while it asks for component permissions, or whether to install a plugin, the question comes back. Before, imports, exports and builds were refused until the window was closed.
- A theme package or project with a component that declares a namespace can be imported or built when the library already has the same component, which is then used. Before, it was refused because the namespace was taken, so that such a project could be built only once.
- Applying a project's components to other themes is refused, with a message, when the project contains components or files that are not installed. Before, those themes showed no components on the lock screen.
- The update notice no longer offers a version that only the GitCode mirror names while GitHub, which answered, has an older one as its latest: the mirror holds copies of GitHub's releases and is never ahead of it.
- ThorVG, which draws the Lottie animations of scenes and components, is updated to 1.1.4, with its security fixes.

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.0 or later. Your themes, wallpapers and settings are kept. If you are upgrading from 1.4 or earlier, also read the upgrade notes of the versions below.
2. **Projects with links among their files no longer open**: The Editor refuses a project that keeps one of its own files or folders elsewhere through a symbolic link or a junction, for example its `pixels` folder on another drive. Move the files back into the project folder, or keep the whole project folder on the other drive.
3. **Theme packages with very large components are refused**: A theme package whose format 2 components come to more than 1 GB in total, once their pictures and sounds are decoded, can no longer be imported. Themes already in the library stay as they are.
4. **Projects that were moved or copied**: After a project is moved, building it asks whether to replace the theme built before, and publishing it asks whether to update the Workshop item it was published as or to make a new one. A project that was not opened on this computer before the update, for example one on a drive that was not connected, leaves the theme built before in the library, beside the new one, the first time it is built.

### Known issues

- Windows may still show "Windows protected your PC" while few people have downloaded this release. Select **More info › Run anyway**.
- HDR videos, and videos at 120 frames a second, have been tried only on an NVIDIA graphics card.
- Importing a video that has to be converted can, on rare occasions, stop with an error; importing it again works.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper, a 4K animated picture with many effects or a theme with many components may fall short of the frame rate set; lower the quality of animated pictures, try a 1080p video, or use fewer components.
- On a 4K display with a modest GPU, a component that fills the screen, such as a large **Ring spectrum**, can still lower the frame rate; make it smaller or lower its glow.
- The ARM64 version has run only in a virtual machine.

## 1.5.0

Released 2026-12-24 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.5.0)

### Installation

- The setup program and AnimeLogon's programs are code-signed: when setup asks for administrator rights, Windows shows a verified publisher instead of an unknown one. Windows may still show "Windows protected your PC" for a new release that few people have downloaded yet.
- AnimeLogon's programs no longer load other programs' files that were placed in their folder. If the program that draws the lock screen has been replaced or altered, it is not started, and Windows' own lock screen is shown. Installing AnimeLogon again repairs it.
- Released versions install and start only plug-ins signed by AnimeLogon's maintainer. Plug-ins released before this version keep working, and can still be installed. Any other plug-in is refused when it is installed; one already installed shows only its still picture. Before installing a signed plug-in, the confirmation shows a verified publisher, and still asks you to confirm what the plug-in can do. Builds made from the source accept any plug-in, as before.
- Setup no longer installs into a folder inside Program Files that accounts other than administrators can change, or that is a link to another location.
- Uninstalling no longer writes through a link in another account's folders: the file that restores an account's lock screen picture at its next sign-in is written into its `%LOCALAPPDATA%\AnimeLogon` only when neither that folder nor `AppData` or `AppData\Local` is a link, and otherwise not at all. With **Also delete my themes, wallpapers and settings**, each account now removes its own AnimeLogon folder when it next signs in, rather than the uninstall emptying it; its settings are still removed at once.

### Wallpapers

- HDR pictures can be imported as wallpapers: a JPEG XR (`.jxr`) picture brighter than SDR white, such as an HDR screenshot from the Xbox Game Bar, keeps its highlights and is shown in HDR on displays in HDR, and brought within SDR on the others and in the settings app. A theme whose wallpaper is an HDR picture needs this version of AnimeLogon or later to be imported. HDR AVIF and HEIF pictures are imported in HDR too when the AV1 Video Extension and HEIF Image Extensions from the Microsoft Store decode them in HDR; a picture they decode only in SDR is imported in SDR, with a notice that says so.
- HDR videos can be imported as wallpapers, by choosing or dropping one wherever a video is imported, and play in HDR on displays in HDR. AV1 and VP9 videos in HDR (PQ or HLG) are kept as they are; HEVC videos in HDR are converted to AV1 where the graphics card has an AV1 encoder, and refused with a message that says so where it does not. An HDR video must be 10-bit 4:2:0 with BT.2020 colors, have an even width and height, and have at most 120 frames a second; one that is not is refused with a message that says what to change, where earlier versions converted it to SDR. On displays in SDR, in the settings app, and on a PC whose graphics card cannot play the video, it is shown brought within SDR; on such a PC the import makes an SDR copy, which needs the AV1 Video Extension or VP9 Video Extensions from the Microsoft Store. A theme whose wallpaper is an HDR video can be exported, and needs this version of AnimeLogon or later to be imported.
- Video wallpapers keep up to 120 frames a second, in sizes up to about 2560 × 1440; an H.264 video at 120 is now copied rather than converted. Larger SDR videos, such as 4K, are still converted to 60, as H.264 cannot carry more at that size; HDR videos can have 120 at 4K. How many frames are shown still follows **Settings > Performance > Frame rate**: with the default of 60, choose 120 or the display's refresh rate to see them all. A video imported before stays at 60 until it is imported again. An earlier version of AnimeLogon that imports a theme with such a video converts it to 60.
- Importing an SDR video at 48 frames a second, or another uncommon rate, no longer fails.
- The Chromium that web wallpapers run on is updated to 150.0.7871.323, with its security fixes.

### Settings app

- When the settings app or the Editor is started with **Run as administrator**, it starts again without administrator rights.
- The new version button in the title bar downloads the setup program directly, from GitHub or the GitCode mirror, whichever this PC can reach. It used to open the release page, which is still under **Settings > About**.
- The title bar can show a notice from the project, such as a link to the Steam edition once it is on sale. Closing it hides it for a time. It is not shown with **Check for updates** off.

### Component data

- When the page is locked, opening it in a window without administrator rights asks for an administrator's approval and then opens the page in the same window. The settings app no longer closes and opens again with administrator rights.

### For creators

- Scenes can have HDR highlights. `hdr` on a layer, fill, emitter or group, from 1 to 20, makes its light that many times as bright as SDR white on a display in HDR, and can move and be a setting; displays in SDR, the settings app and the still picture bring the scene's brightest to white. In the Editor it is HDR brightness, under a layer's Advanced properties. A scene that uses it is format 4, which needs this version of AnimeLogon or later to be imported; a scene without it is drawn exactly as before.
- The documentation for making plug-ins (the `animelogon-plugins` skill and the plug-in references) has been removed. Installing and using plug-ins does not change.
- Components have four more limits, which a normal component comes nowhere near. One `calc()`, `min()`, `max()` or `clamp()` nests at most 32 deep and holds at most 256 values; `color-mix()` nests at most 8 deep; one expression chains at most 256 operations one after another (`a + b + c + …`), and a longer one is written as shorter runs, each in parentheses: `(a + b + …) + (c + d + …)`. A component past these is refused with the line that goes past them. And working one length out takes at most 1024 steps, which only font sizes written as several `em` of the one above, level after level under a font size that is a `min()`, `max()` or `clamp()`, add up to: such a value is left out, and the property keeps what it inherits.

### Fixed

- A web wallpaper that kept sending sound without a pause could stop the lock screen's sound from responding.
- The log no longer names the function of a component that a key press led to.
- Closing a media player while AnimeLogon was reading what it played could, on rare occasions, close the settings app, or leave the lock screen without media information for a moment.
- A component could end AnimeLogon's lock screen, leaving Windows' own: with a value nested extremely deep, with font sizes each written as several `em` of the one above, with a backdrop whose shape follows its plate's fill under a theme that has a material, or with sizes that add up to no number. The first is now refused, in the second the font size stops growing, the third is drawn, and in the fourth only that panel is not drawn.
- A component's request for an address on the internet over `http` or `ws` is not sent when its connection turns out to lead into the local network. (Over `https` and `wss` the certificate already rules that out.)
- In the settings app, a video wallpaper that cannot be played is shown as its still picture, and the previews of the other themes keep moving. One such video used to leave every preview in the window still until the window was opened again.
- The pictures on the cards in **Themes** and under **Recent** in the Editor show components behind the layers that cover them, as the lock screen does. Components were drawn in front of everything on the cards of animated pictures until their layers had been drawn, again and again in a library with more than six such themes, and on the cards of projects whenever a project was opened or the Editor was closed. A card now leaves such components out until its layers are there. The card of a project saved before is corrected the next time the project is opened and closed.
- Pointing at a card in **Themes** whose wallpaper then plays no longer makes its components disappear.

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.0 or later. Your themes, wallpapers and settings are kept. If you are upgrading from 1.3 or earlier, also read the upgrade notes of the versions below.
2. **Plug-ins from anyone but AnimeLogon's maintainer stop running**: One that is already installed shows only its still picture, and it cannot be installed again. The plug-ins AnimeLogon's maintainer has released keep working without an update.
3. **Some HDR videos are now refused**: Earlier versions converted any HDR video to SDR. One that cannot be kept in HDR is now refused, with a message that says what to change; so is one in HEVC on a PC whose graphics card has no AV1 encoder. To use such a video as before, convert it to SDR first.
4. **Wallpapers imported before stay as they are**: Import an HDR video or picture again to have it in HDR, and a video of more than 60 frames a second to have all its frames.
5. **Themes made in 1.5 may not import in 1.4**: Themes whose wallpaper is an HDR picture, an HDR video or a scene with HDR highlights need 1.5. When you share one, ask the other person to upgrade.

### Known issues

- Windows may still show "Windows protected your PC" while few people have downloaded this release. Select **More info › Run anyway**.
- HDR videos, and videos at 120 frames a second, have been tried only on an NVIDIA graphics card.
- Importing a video that has to be converted can, on rare occasions, stop with an error; importing it again works.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper, a 4K animated picture with many effects or a theme with many components may fall short of the frame rate set; lower the quality of animated pictures, try a 1080p video, or use fewer components.
- On a 4K display with a modest GPU, a component that fills the screen, such as a large **Ring spectrum**, can still lower the frame rate; make it smaller or lower its glow.
- The ARM64 version has run only in a virtual machine.

## 1.4.0

Released 2026-12-20 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.4.0)

### Themes

- When a time period of the rotation begins or ends while the lock screen is showing, the lock screen fades to that period's theme without being unlocked first. Displays whose theme stays the same are not affected. The change waits until nobody is using the mouse, the keyboard or the touch screen, and for an hour after somebody last used a web wallpaper or a component with a frontend script.
- **Theme material**, above the wake transition on a theme's page and under **Theme settings** in the Editor, sets what the background plates of all the theme's components are made of: acrylic, clear glass, liquid glass, light acrylic or a solid color. A plate whose own material has been chosen keeps it. Themes have none until one is chosen, so they look the same as before. A theme package with a theme material needs this version or later.

### Components

- The cards of the **Flip clock**, **Date card**, **Note** and **Cover card**, the dial of the **Analog clock** and the disc in the middle of the **Ring spectrum** can now be made of any material, liquid glass included. Their default look is the same, and what was set for them before is kept.
- **Flip clock**: while a card flips, the old and the new figure no longer show through each other on translucent cards, and the card's color no longer jumps as the flip begins and ends. The half that turns darkens slightly as it folds.
- A background plate's **Fill** is now called **Material**. The six choices there were look the same as before.
- New material: **Liquid glass**, clear glass whose edge bends and catches light. **Refraction**, **Bevel width** and **Dispersion** set how the edge bends what is under it; the outline's settings set the light on it.

### Component data

- The page shows far less explanatory text. What a component's author explains is behind the information icon beside its name, and an item without a date shows a calendar icon while it is pointed at. The handle that puts a list's items in order now appears when an item is pointed at.

### Fixed

- On networks where GitHub is out of reach, the check for a new version and the **Discover** page no longer come up empty at times when GitCode's API refuses requests because too many were made.
- alc: after an update, `alc update` names the version it updated to. It named the old version twice.
- A component that reaches far past the screen's edges, such as a **Ring spectrum** filling the screen with **Properties › Glow** on, takes much less graphics memory and lowers the frame rate less. The difference is largest on a 4K display and with an integrated GPU.

### For creators

- An engine can be told to stop while the lock screen stays up, as another theme may now take its place there. A program a plugin runs outside AnimeLogon's job should leave then too; [the engine's reference](skills/animelogon-plugins/reference/engine.md) says how to tell.
- `<backdrop>` takes `fill="liquid"`, with `refraction`, `bevel`, `dispersion` and `glass-tint` ([reference](skills/animelogon-components/reference/format-2.md#settings-backdrop)). Earlier versions do not accept a component that writes these.
- A `<backdrop>` can be the card, dial or disc a component lays out (`around="element"`), hold materials of the component's own (`<option>`) and belong to one option of a choice (`toggle={Settings.look == "card"}`). Its `sheen` can be limited to the materials named after the number. Earlier versions do not accept a component that writes these ([reference](skills/animelogon-components/reference/format-2.md#settings-backdrop)).
- `theme.xml` has `<material ref="liquid"/>`, in the new theme format 4 ([reference](skills/animelogon-components/reference/theme-package.md)). A component's ready-made `fill` takes the theme's material without any change to the component.
- On the Component data page, a module's `detail` and a `<note>` without a web address are shown from an information icon instead of being written out, so a label should say by itself what to fill in.

### License

- AnimeLogon is now under the Mozilla Public License 2.0 with the Commons Clause. Using, modifying and sharing it free of charge remains permitted, including within companies; selling it, or a product or service whose value comes entirely or substantially from it, is not. Components made from the built-in ones or from the component guide may still be sold. The plug-in guide is now under the MIT License, like the component and scene guides. Earlier releases keep the license they were published under ([Licenses](documentation/licenses.md)).
- The AnimeLogon name and logo are reserved. They may be used to refer to AnimeLogon and shared with unmodified copies; modified versions that are distributed must use another name and logo ([Name and logo](documentation/licenses.md#name-and-logo)).

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.0 or later. Your themes, wallpapers and settings are kept. If you are upgrading from 1.2 or earlier, also read the upgrade notes of the versions below.
2. **The theme can change while the lock screen is showing**: This concerns only a theme rotation with time periods. Before, the next period's theme came in the next time the screen was locked.
3. **Plug-ins**: Plug-ins made for 1.3 go on working. If a time period changes a plug-in's theme while the screen is locked, a transition the plug-in plays on the desktop after unlocking may still play until the plug-in is updated.
4. **Themes made in 1.4 may not import in 1.3**: Themes with a theme material need 1.4. When you share one, ask the other person to upgrade.
5. **The license has changed**: See **License** above. Using AnimeLogon free of charge is not affected.

### Known issues

- The programs are not code-signed. If Windows shows "Windows protected your PC", select **More info › Run anyway**.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper, a 4K animated picture with many effects or a theme with many components may fall short of the frame rate set; lower the quality of animated pictures, try a 1080p video, or use fewer components.
- On a 4K display with a modest GPU, a component that fills the screen, such as a large **Ring spectrum**, can still lower the frame rate; make it smaller or lower its glow.
- The ARM64 version has run only in a virtual machine.

## 1.3.0

Released 2026-12-15 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.3.0)

### The Editor: wallpapers that move

The Editor is a window of its own for making themes. **Create a wallpaper**, in the theme library or on the **Discover** page, opens it. [animelogon.com](https://animelogon.com) has step-by-step tutorials and the full documentation; **Tutorials** on the Editor's home page and in its **⋯** menu opens them.

#### Projects

- Work is kept as a project, a folder you can back up and copy, in Documents unless you choose another place. Changes are saved as you make them. A project starts from a picture, a video, a PSD file or nothing, or from a theme of your own with **Edit › New project from this theme** in the theme's menu.
- **Build theme** adds the theme to the theme library; building again replaces the theme built before. A project can also be exported as a theme package (.altheme).
- A project started from a layered Photoshop file (.psd, .psb) keeps the names, order, visibility, opacity and blend modes of its layers and groups. Masks, clipped layers, text and smart objects come as the pixels the file keeps of them. What cannot be kept, such as adjustment layers and layer styles, is listed when the project opens. RGB and grayscale files with 8 or 16 bits per channel are supported.
- The home page has three example projects, **Lake**, **Aurora** and **Snowy Forest**, whose layers, masks and effects can all be changed. Everything in them is in the public domain (CC0), so themes made from them can be published.

#### Layers

- Pictures, fills and particles can be added as layers of their own, moved, resized and turned on the stage, and grouped and ordered in the list. Layers and particles have blend modes whose results match Photoshop's.
- **Cut out** makes a character or another part of a picture a layer of its own and fills the background behind it: click what you want, hold Alt and click what you do not, and correct the rest with a brush and an eraser that keep to the picture's edges.
- Components can lie between layers: a spectrum behind a character, or petals falling in front of a clock. The theme keeps its layers, and whoever uses it can move components to another place among them.
- A layer can be attached to a bone or to the mesh of another layer and then moves, turns and bends with it, such as a hairpin with the head.

#### Effects and particles

- **+** over the list of layers adds effects that are ready to use: hair in the wind, water, breathing, light rays, glow, drifting clouds, a slow camera, and particles such as petals, snow, rain and fireflies.
- **Add effect…** lists every effect by group (motion, distortion, light, filters, particles, camera), each shown moving on the selected layer's own picture. Effects can be searched by name.
- An effect can be limited to part of the picture, with a ready-made area or a mask you paint. **Mix** sets how much of the effect shows over the picture.
- Particles can take their size, speed, opacity, angle and spin from a range, lie near and far and out of focus, change along curves over their lives, drift in turbulence and vortices, and use up to eight pictures.
- Effects, particles, the sway of bones and camera movement can be saved as presets of your own, and exported as files (.alpreset) to share.

#### Bones and shapes

- **Bones** make hair, ribbons and clothes in a picture sway: draw one line along a lock of hair, and the rest of the figure stays still. Wind, joints, weights and the mesh can all be adjusted. **Pose** mode poses single bones and records keyframes.
- A chain of bones can have **Physics** and follows the body it hangs from, with the presets **Long hair**, **Short hair**, **Scarf** and **Spring**.
- A layer with bones can have shapes, such as a mouth opening, edited with a deform brush or by its vertices.
- **Eyes** lets a character close its eyes, blink and look about: draw a box round the eyes, adjust the lines the Editor finds, and choose **Generate**.

#### Timeline

- The timeline plays, steps through and edits keyframes, shown as a **Dope sheet** or as **Curves**, with auto key, snapping, scaling of a selection, and loops that close smoothly.
- Values that change together can be put in a clip with its own length, repeat and random interval, so that both eyes blink every few seconds.
- Additive tracks lay keyframes over the motion a value already has. Each track has a weight.

#### Following sound, data and the user

- Most values can follow the sound, the time of day, the battery or the progress of waking, along a curve you can edit.
- Values and switches can be exposed to whoever uses the theme, and appear under **Wallpaper properties** on the theme's page. Exposed properties can be grouped, ordered, shown on a condition and named in four languages, up to 64 in a theme.

#### Working in the Editor

- **F1** shows every keyboard shortcut. Space plays and pauses, the arrow keys nudge layers, and undo and redo name the step they act on.
- The lock screen preview shows everything that moves in a project. The time the graphics card takes for each frame and the video memory in use are shown under the stage.

### Importing animated pictures

- Theme packages (.altheme) exported from the Editor can be imported on another PC with all their layers and motion. **Import… › Theme › Animated picture (scene)** creates a theme from a scene file (.alscene).
- **Settings › Performance** has the quality, video memory limit and particle density of animated pictures.

### Components

#### Added

- A component can be tilted and shown in perspective, or fitted by its four corners to a wall, a screen or another flat surface in the wallpaper. Both are under **Properties › 3D transform** on the component's page. Its shadow, glass and reflection follow, and its buttons and sliders still work.
- A reflection can turn with its component, slant to a side, change how strongly it shows perspective, and be fitted to the floor.
- Built-in components can glow: **Properties › Glow** sets the strength, range, softness and color. It is off by default.
- Built-in components can blend with the wallpaper: set **Blend mode** to **Overlay**, **Soft light**, **Screen**, **Multiply** or **Difference**.
- **Audio spectrum** and **Ring spectrum** have the new styles **Blocks** and **Dots**. The ring can also be a **Line** or a **Filled line**, rotate by itself, and show a picture of your choice, or nothing, in its center. A gradient can run across each shape by itself.
- Gradients can be changed to **Bands** with sharp edges, up to five.
- The background plate can be filled with a picture of your choice, and its border can glow.
- Clock components can have a **Date format** and a **Language** of their own, whatever the clock settings of the lock screen. The digits of **Clock** can cross-fade when they change.
- The cover of **Cover card** can be to the right of the text.
- The entrance of every component can be delayed by 0 to 60 seconds.

#### Changed

- A component can be made larger than the screen, up to four times it each way, and placed partly past the screen's edges. Before, a component set larger than the screen was made smaller and centered; it now appears at the size and place that are set.
- Components can no longer switch the theme on the lock screen. The theme library and the theme rotation decide which theme is shown.
- **Content** on a component's page is open at first.

### Theme library, theme page and settings

- In a theme with layers, parts cut out of the wallpaper, such as a character, are shown in front of components. The right side of the theme page starts with an outline of layers and components from front to back; drag a component to move it in the order.
- Themes in the theme library can be dragged into an order of your own. Favorites still come first, and a theme moves to its new place as soon as it is added to or removed from your favorites.
- After you change a theme made by someone else, **Restore original version** is at the top of its page.
- The first step of **Import…** is **Theme**, **Wallpaper Engine** or **Component**. The **New theme** dialog is gone: to make a theme from a wallpaper that is already in the library, choose **Edit › Duplicate…** in a theme's menu and change the wallpaper.
- Duplicating, renaming, credits, exporting and resetting are now under **Edit** in a theme's menu.
- **Export theme package…** can export the font files the theme uses along with it.
- The lock screen can be previewed at an upright 9:16.
- The settings page has a list of its groups on the left, and **Display language** has a globe icon beside it.
- **Discover**, at the right end of the top bar, opens the Editor and tells how wallpaper sharing is coming along.
- The Simplified and Traditional Chinese texts are worded more formally.

### Lock screen and setup

- When the PC starts, AnimeLogon covers the sign-in screen sooner, so the PIN or password box is seen for less time, or not at all.
- The programs are now always installed in `C:\Program Files\AnimeLogon` (about 60 MB). The drive chosen in the setup program holds the themes, wallpapers, components and what draws web wallpapers. Upgrading moves the programs and leaves everything else on the drive it was on.
- While the display is off and the PC is not locked, as on a laptop with its lid closed, AnimeLogon no longer draws a picture for the next lock screen, so the graphics card is left alone.

### Plug-ins

- A plug-in's picture can have several layers, such as characters and desks, and components can be placed between any two of them. The plug-in has to support it.
- A plug-in's music and voice play on the device chosen in **Settings › Sound › Output device**. Before, they always played on Windows' default device. The plug-in has to support it.
- When Windows signs in automatically and goes to the desktop without the lock screen having been used, a plug-in that was working is no longer counted as having failed.
- The theme of a plug-in whose picture is in front of components no longer turns black on the lock screen when **Blur** is set.

### Fixed

- On an upright display, or another narrower than 16:9, components placed for a landscape display no longer run off the left or right side.
- With **Span across displays**, every frame of a wallpaper that moves appears on all the displays at once, and while you enter your password the blurred wallpaper on the other displays is blurred equally and runs on across their edges.
- A web wallpaper that starts with the PC has a minute to show its page. Before, it was counted as failed after 15 seconds.
- Opening AnimeLogon again right after closing it no longer does nothing. When the WebView2 that shows its windows ends unexpectedly, the window loads again instead of staying empty.
- Resizing the window no longer restarts a plug-in or a web wallpaper in the preview.
- Large components that move, such as a spectrum, no longer drop frames in the preview or slow the wallpaper down. Blurred web and plug-in wallpapers move more smoothly. The window no longer stops responding for a moment each minute while the theme library updates its pictures.
- In the previews on the theme page and in the library, a component placed in front of a spectrum or another moving component is no longer hidden behind it. The lock screen has always drawn them in the right order.
- The settings window and the Editor no longer use more and more memory the longer they stay open. It grew fastest with a spectrum or another moving component in a preview.
- Zooming the preview keeps the point under the pointer in place. Pressing Esc while you drag, resize or rotate a component puts it back where it was.
- The keys for undo, redo and zooming work right after a list, a slider, a switch or the color picker was used.
- Two colors of a gradient can be dragged to the same place. Before, at some places, the whole gradient went back to its default.
- The line width settings of **Ring spectrum** and **Performance chart** now have an effect.
- The background plate takes in the AM/PM of **Clock** and the icon of **Now playing**; a reflection begins at the plate's lower edge; the time of **Word clock** can be read on a light plate.
- A picture that fills a frame with a border no longer leaves a thin line between them.
- When the effects of a component are larger than the graphics card can draw, only that part is missing and the other components are still shown.
- Putting a component's **Rotation** back keeps the component where it is.
- Importing a font file that a theme was missing shows the theme in that font at once.
- When a theme package is too large, the message says which file and how large it may be. When a theme package or a component was made for a later version, the message says that AnimeLogon needs to be updated.
- A message at the bottom of the window no longer takes clicks meant for what is under it.

### For creators

**Components**

- New ready-made groups: `<textstyle>` (every style setting of a piece of text), `<glow/>`, `<blend/>` and `<datetime/>` (date format and language). `extend` can be written on any element that holds text, and `extend:id={condition}` refers to a group only while the condition holds.
- `<spectrum>` takes `shape="ring"`, the styles `blocks` and `dots`, and the attributes `cells`, `track-opacity`, `spin`, `waves`, `drift` and `gradient="own"`.
- Panels take the attributes `rotate-x`, `rotate-y`, `perspective`, `plane`, `reflection-plane` and `delay`; `size` goes up to 200, and `offset-x` and `offset-y` from -500 to 500. `<reflection/>` takes `turn`, `perspective` and `skew`.
- `Time.format(pattern, language, zone)` and `Panel.tilted` are new. `<backdrop around="content">` takes in what stands outside the element.
- A component can have up to 320 settings instead of 256.
- `Theme.next()` and `Theme.previous()` are gone. A component whose markup calls them no longer loads, and in a script they are an error.
- Lengths in `em` in a style sheet go by the element's final font size.

**Scenes**

- The scene format is now 3. It adds a main timeline, clips that keyframes share, keyframes that follow an input, additive keyframes, shapes of a rig, layers attached to bones and meshes, 16 blend modes, `mix` on effects, the water effect `water`, and more particle attributes. Format 2 is still read. Scenes that use what is new need this version. See the [scene reference](skills/animelogon-scenes).

**Plug-ins**

- `<layers>` in `plugin.xml` names the layers of the picture, and the engine says with each frame how far each covers it. The engine reference has a new section, Sound, on how a plug-in's sound follows AnimeLogon's sound settings.

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.0 or later. Your themes, wallpapers and settings are kept. If you are upgrading from 1.1 or earlier, also read the upgrade notes of the versions below.
2. **Plug-ins**: 1.2 refuses a plug-in that uses the new plug-in features, so upgrade AnimeLogon first and then the plug-in. Plug-ins made for 1.2 go on working.
3. **The programs move to drive C**: If AnimeLogon was installed on another drive, upgrading moves its programs to `C:\Program Files\AnimeLogon`. The theme library stays on the drive it was on. An icon pinned to the taskbar may have to be pinned again.
4. **Some components may change in size or place**: Components larger than the screen now appear at the size and place that are set. On upright and other narrow displays, components that ran off the left or right side are moved in or made smaller.
5. **Some third-party components may not load**: Components that switch the theme with `Theme.next()` or `Theme.previous()` need an update.
6. **Themes made in 1.3 may not import in 1.2**: Themes with layers or animated pictures, or with a 3D transform or an entrance delay set on a component, need 1.3. When you share a theme, ask the other person to upgrade.
7. **Do not run an earlier setup program over 1.3**: If the theme library is on another drive, AnimeLogon no longer finds it. If that has happened, uninstall AnimeLogon without deleting the themes, then install 1.3 and choose the same drive.

### Known issues

- The programs are not code-signed. If Windows shows "Windows protected your PC", select **More info › Run anyway**.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper, a 4K animated picture with many effects or a theme with many components may fall short of the frame rate set; lower the quality of animated pictures, try a 1080p video, or use fewer components.
- On a 4K display, a component made very large, such as a **Ring spectrum** filling the screen, can lower the frame rate, the more so with **Properties › Glow** on and on a modest GPU; make it smaller or lower its glow.
- The ARM64 version has run only in a virtual machine.

## 1.2.1

Released 2026-12-07 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.2.1)

### Added

- A plug-in that failed three times in a row on the lock screen, and shows only its still picture since, can be started again: choose **Try again** beside it in Settings › Plug-ins, or on its theme's page.

### Changed

- With **Graphics card** (Settings › Performance) on **Same as Windows**, and nothing chosen for AnimeLogon in Windows' graphics settings, the card is now the one the main display is connected to. Before, Windows gave each program its own default: on some laptops with two cards the lock screen was drawn on the dedicated one, which woke up for every lock, while the settings named the integrated one. To keep the dedicated card, which draws a demanding plug-in or web page more smoothly, choose it under **Graphics card**.

### Fixed

- The lock screen shows as many frames a second as the display and the frame rate settings allow. Before, it showed at most half the display's refresh rate: on a 60 Hz display, a 60 fps video wallpaper or a plug-in's scene was shown at 30, and components' animations and the wake transition moved at half the rate too.
- **Mute while other audio plays**: with a plug-in's theme, a program that only listens to the sound output (a Rainmeter visualizer, a screen recorder) no longer mutes the plug-in's background music over and over, so that it kept cutting out or was hardly heard. Such a program is recognized after two mutes at most, with any wallpaper, and stays recognized on later lock screens while it runs.
- When Windows' own lock screen came up in front of AnimeLogon's, a plug-in waiting behind it was taken for one that had stopped drawing, and after three such locks only its still picture was shown. It now carries on once Windows' lock screen is dismissed.
- The page of a plug-in's theme no longer offers background music, which never played there: the plug-in plays the music, and the page says so.
- When another program turns Windows' own lock screen back on, so that it comes up in front of AnimeLogon's, AnimeLogon turns it off again within a few seconds. Before, **Enable AnimeLogon** had to be turned off and on. While AnimeLogon is turned off, Windows' lock screen is left as it is.
- With a graphics card chosen in Settings › Performance › Graphics card, or in Windows' graphics settings, everything AnimeLogon draws now stays on that card. Before, the settings app's own window, the components on a theme's page, the previews of scenes and plug-ins, the trial run when a scene or a web page is imported, and the still picture a plug-in draws between lock screens still used Windows' default card: on a PC with two, both were at work, or kept waking up, and the theme page stuttered. The settings app's own window moves to another card chosen the next time it is opened.
- The theme page is smoother. Components that move share one graphics device, instead of each making its own. Dragging a setting no longer restarts the program that draws a scene, a plug-in or a web page, once for the drag and again after it; and while settings are being tried out, the picture for the sign-in screen is drawn once they have been left alone for 10 seconds, not after every change.
- Opening the settings app right after closing it, with another display language chosen in between, could leave its window empty.
- A plug-in on a slow graphics card has more time before it counts as failed: 5 seconds instead of 2 without a new frame, and 3 seconds instead of 1.5 to take over the screen on waking.
- The page of a plug-in's theme says when the plug-in's sound will not play because **Play sound** is turned off in Settings, with a button that opens the setting, as other themes' pages do for their background music. It shows on the theme's page and beside the plug-in's own sound settings, as soon as one of its sounds is turned on.

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.2, 1.1 or 1.0. Your themes, wallpapers and settings are kept. If you are upgrading from 1.1 or 1.0, also read the upgrade notes of the versions in between, below.
2. **The graphics card may change on a PC with two**: With **Graphics card** on **Same as Windows** and nothing chosen for AnimeLogon in Windows' graphics settings, the lock screen is now drawn on the card the main display is connected to, on many laptops the integrated one. If a demanding plug-in or web page is less smooth than before, choose the dedicated card in **Settings › Performance › Graphics card**.
3. **More frames take more power**: The lock screen now reaches the frame rate that is set, where it used to show at most half the display's refresh rate. To save power, choose a lower **Frame rate** in **Settings › Performance**.
4. **A plug-in that shows only its still picture**: If it stopped after three failures in an earlier version, choose **Try again** beside it in **Settings › Plug-ins**, or on its theme's page.

### Known issues

- The programs are not code-signed. If Windows shows "Windows protected your PC", select **More info › Run anyway**.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper or a theme with many components may fall short of the frame rate set; try a 1080p video or fewer components.
- The ARM64 version has run only in a virtual machine.

## 1.2.0

Released 2026-12-05 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.2.0)

### Fixed

- On the 1.1.0 lock screen, the audio spectrum and ring spectrum did not move with the sound. They do again.
- When the output device goes away during playback (a display's speakers as the display sleeps, a Bluetooth headset that disconnects, a USB sound card pulled out), the lock screen's sound carries on through the new output, and moves back once the device returns. With no output device at all, it tries again after 3 seconds, then 6, up to once a minute, so music carries on when a USB device is plugged back in.
- Now playing shows the media session that is actually playing, not the one Windows has selected (often a paused browser tab or a stopped player). While another session plays too, the one shown stays, and the lock screen's playback controls act on it. Between tracks, the last title and cover stay for up to 3 seconds instead of flickering.
- On a 5.1 or 7.1 output device, spectra respond to stereo sound as strongly as on a stereo device.
- **Mute while other audio plays**: a chat program whose chime happens to stop and start just as the background music gives way and returns is no longer taken for an echo of the music and ignored for good. Its calls still mute the music.
- A rotated component no longer shifts when its content changes size, such as a clock's digits each minute or its date being hidden: it turns about the point that holds it in place, the side nearest the edge or center of the screen. Rotating, resizing or moving a rotated component on the theme page leaves it where the preview showed it. A rotated component that is not centered on the screen moves after updating, the further the more it is turned (by about its own height when turned upside down); move or rotate it once to place it again.
- Dragging, resizing or rotating a component on the theme page follows the pointer from the start. One pressed right after the pointer reached it, or right after another change, no longer moves in jumps behind the pointer. Pressing a component again just after letting go of it carries on moving it instead of doing nothing. The preview no longer flickers for a frame as a drag starts and ends: the moved component, its frosted glass and a spectrum in it stay in place. The first drag of a component after the settings window opens no longer stalls for a moment, and the selection box and the component keep closer to a moving pointer.
- A web wallpaper no longer plays a moment of its sound straight to the default output as it starts, heard as a burst cut off mid-sound, whatever the volume, **Play sound** or **Mute while other audio plays**. Its sound now plays only as the settings say, on the lock screen and in the lock-screen preview.
- A web wallpaper's sound no longer crackles in its first second, on the lock screen and in the lock-screen preview.
- With a plug-in whose picture follows the time of day, the password screen behind the wake shows the room as it looks now, also when the light changed while the screen stayed locked (locked in the afternoon and woken at night, or locked overnight). It used to show the picture from before the lock, so waking the screen jumped from night back to daylight. The plug-in's engine has to support it.
- Uninstalling AnimeLogon also ends a program a plug-in left running on its own, such as a plug-in's transition into the desktop waiting on the sign-in screen after a restart or on another account's lock screen. It used to keep running and hold the plug-in's folder, which then stayed behind.

### Changed

- While the background music is what is heard, spectra and web wallpapers follow the track itself, whatever the volume settings, at volume 0 too. While the music gives way to another program, they follow that program's sound.
- The settings app's previews give way to other programs' sound too: while another program makes sound, the preview's background music, web wallpaper and plug-in fall silent within half a second, and come back over a second and a half once it has been quiet for a while.
- A plug-in's own sound follows **Settings › Sound**: silent while sound is off, and at the chosen volume. Its music fades out while another program makes sound; a character's speech carries on over it.
- A photo on the lock screen is kept in memory only as large as it is drawn, so themes with many photo frames use much less memory.
- The settings app's previews draw panels that move on their own (CSS animations and transitions) frame by frame, as the lock screen does.
- **Component data** page: fields are saved a moment after typing stops and when you leave them. Text typed at the foot of a list becomes an item without pressing Enter. Closing the settings window saves what the fields hold.
- A theme imported from Wallpaper Engine credits its Steam Workshop author, title and item. The theme library shows the credit, and you can change it.
- Resizing a component on the theme page is finer: dragging a corner changes its size by a tenth of a percent of the screen height instead of jumping in steps of half a percent, and the arrow keys in the **Size** field step by 0.1 (1 with Shift). The **Size** slider is spaced by ratio, so small components, which most are, take up as much of it as large ones.
- The theme page's preview zooms: hold Ctrl and turn the mouse wheel (or pinch on a touchpad) to zoom about the pointer, turn the wheel to move it up and down, hold Shift to move it across, or drag it with the middle mouse button. The zoom level is shown at the bottom right; click it or press Ctrl+0 to see the whole screen. Zoomed in, moving and resizing a component goes to 0.01% of the screen.
- On the theme page, double-click where components overlap to select the one underneath. Each further double-click, or click in quick succession, goes one further down, and from the bottom back to the top.
- **Background music** on the theme page takes several audio files: **Add audio files…** picks one or more at once, and the list lets you listen to each or remove it. Two or more play one after another in random order, never the same one twice in a row and every one before any plays again, and each lock goes on where the last left off. **Crossfade** also blends one file into the next. A theme exported with several files carries them all.
- While another app plays audio and the lock-screen preview's sound is muted for it, the preview says so beside **Turn sound off**.

### For creators and developers

- A theme's `<music>` may hold up to 32 `<sound ref name?>` instead of a `ref` (`music/<name>.<ext>` in a package), played in random order; settings.ini's `theme.<id>.music` takes up to 32 comma-separated library files. AnimeLogon 1.1.0 refuses a theme whose `<music>` holds `<sound>`s.
- A format 2 component can draw a picture from data (a photo, a cover, a fetched image) as a CSS background image.
- A spectrum's `stroke` written as a number is read as the line width instead of being refused as a colour.
- A plug-in can offer a colour setting (`<color>`) and a group of settings on a page of its own (`<group menu="yes">`), where switches with a picture show as tiles as they do on the theme page, and up to 128 settings instead of 32. `when` also takes `!$id=value`. AnimeLogon 1.1.0 refuses a plug-in that uses any of these. The plug-in contract's command gains `soundLevel` and `voiceLevel`.
- A plug-in part's unique choice can have options that several instances hold at once (`<option shared="yes">`), such as an "Automatic" beside each character by name: choosing one swaps nothing with the other instances. AnimeLogon 1.1.0 refuses a plug-in that uses it.
- A plug-in's engine can ask, as it draws the next screen's still, for that room to be drawn again after a while (`Status::prepareAgainMs`, at least 2 minutes). AnimeLogon draws it again while you use the desktop and bakes the sign-in background from it, so a plug-in whose picture follows the time of day no longer shows a still hours old at the next lock.
- A plug-in can bring components to the component library (`components/<name>.alcomp`), with the fonts their font settings default to. They are installed with the plug-in and again with each update, which replaces the earlier copy in place, so themes that use them keep them. The person adds them to a theme; the plug-in's own theme does not change. On the Components page they read "Installed with the plugin" and the plug-in's name, and the "Installed with a plugin" filter lists them. Uninstalling the plug-in takes those no theme uses.
- `parser` checks, lists and packs plug-ins. Source builds no longer make a separate `plugin_check`.
- `parser lsp` is a language server for components: problems as you type, completion, hover with descriptions from the component reference, go to definition, find references, rename, formatting, an outline, signature help and quick fixes. `alc lsp` starts it.
- Checking a component reports every problem at once, with its column. `parser shot` waits for the first request of each `<fetch>` before taking the picture.
- alc is installed with a PowerShell script (`irm … /install.ps1 | iex`) and updated with `alc update`, from GitHub or a mirror (`--mirror`, `ALC_MIRROR`). It is no longer published to npm. Each stable alc release carries a VS Code extension. `alc doctor` is now `alc info`.
- A panel's `rotate` turns it about the point of its box its anchor holds (the middle of its top edge for `anchor="top"`), not the middle of its box, so it stays in place as its content grows or shrinks. A centered panel turns as before.
- On the lock screen a plug-in's engine can write a fresh still when the light has moved on since the still the screen came up on (`--still-out` in host mode, `Status::stillSequence`, `stillRevision` and `stillRoom`). AnimeLogon takes it into the library and bakes the sign-in background from it before the wake. AnimeLogon 1.1.0 passes no `--still-out` in host mode, and an engine then writes none.

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.1 or 1.0. Your themes, wallpapers and settings are kept. If you are upgrading from 1.0, also read the upgrade notes of 1.1.0 below.
2. **A rotated component that is not centered moves**: It now turns about the point that holds it in place, so after the upgrade it sits a little away from where it was, the further the more it is turned (by about its own height when turned upside down). Move or rotate it once on the theme page to place it again.
3. **Plug-in sound follows Settings › Sound**: **Play sound** is off by default. A plug-in that reads AnimeLogon's sound settings, such as Shittim Logon plug-in 2.1, is silent on the lock screen while it is off. If a plug-in theme has no sound after you update the plug-in, turn on **Settings › Sound › Play sound**. Earlier plug-in packages play as before.
4. **Themes and plug-ins made for 1.2 may not install in 1.1**: 1.1 refuses a theme with more than one background music file, and a plug-in that uses the new plug-in features, Shittim Logon plug-in 2.1 among them. When you share a theme, ask the other person to upgrade to 1.2.

### Known issues

- The programs are not code-signed. If Windows shows "Windows protected your PC", select **More info › Run anyway**.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper or a theme with many components may fall short of the frame rate set; try a 1080p video or fewer components.
- The ARM64 version has run only in a virtual machine.

## 1.1.0

Released 2026-12-04 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.1.0)

### Built-in components: from 5 to 42

The settings app includes 42 components. They cover time, astronomy, media, calendar and to-do, system status, text, pictures and decoration, and controls. All are rewritten in component format 2. The default look is a dark acrylic card. Names, settings and descriptions come in four languages.

#### Time and date (13)
- **Clock** (in 1.0): adds Date position (Above the time or Below the time). The date is above by default.
- **Compact clock**: Time, date and day of the week in one line, suited to a corner. AM/PM goes before or after the time, following each language's custom. Seconds and separators are configurable.
- **Analog clock**: An analog dial.
- **Flip clock**: Hours and minutes are printed on cards, with one digit per card or two digits per card. It can show seconds. AM/PM appears in small type in a corner. When a digit changes, you can choose the upper half flipping down, a fade, or a direct switch. The cards can be acrylic, light or transparent. Slit width, Slit color and Slit opacity adjust the line across the middle of the card.
- **Stacked clock**: Hours above, minutes below, in large two-digit type. It can be solid, outlined, gradient-filled or frosted, or outline only the minutes. The second line can be offset. A narrow column beside it shows the day of the week, the date and AM/PM.
- **Word clock**: Tells the time in words, in 简体中文, 繁體中文, 日本語 or English. It can read the clock face or speak colloquially (“quarter”, “half”, “in the morning”). Chinese and Japanese can be set vertically.
- **Date card**: adds Day of the week position (above or below).
- **Calendar**: The days of the month in rows of seven, with today marked in the accent colour. Whether the week starts on Monday or Sunday follows the lock screen language. Days of other months, the weekend colour and ISO week numbers are configurable.
- **Countdown** (in 1.0): When newly added to a theme, it counts down to the next 1 January by default.
- **Anniversary**: How many days have passed since a date, or how many days remain until the next anniversary. On the day itself it shows which anniversary it is. In a common year, 29 February counts as 28 February.
- **Time progress**: How much of today, this week, this month and this year has passed. It is calculated by the minute and rounded down. It can be shown as a progress bar or a ring.
- **Lunar calendar**: The Chinese lunisolar calendar date, the 24 solar terms and traditional festivals, checked against the Hong Kong Observatory's tables.
- **World clock**: Shows the time in 2 to 4 cities at once, and how far each is ahead of or behind local time. Cities are found by searching for a name.

#### Astronomy (2)
- **Moon phase**: Draws tonight's moon from the date and time, flipped left to right in the southern hemisphere. It shows the phase name and the illuminated fraction. It can show the date of the next full moon.
- **Sunrise and sunset**: The sun's position on an arc, and the sunrise and sunset times for the chosen place (in local time). Search for a city name, or enter latitude and longitude directly.

#### Media and music (6)
- **Now playing** (in 1.0): The icon, progress bar and time sit on one centre line. No card is drawn when nothing is playing.
- **Cover card**: An acrylic card tinted with the colours of the cover. The cover is larger and has a drop shadow. Below the progress bar are the time played and the time remaining.
- **Playback controls**: Previous, play/pause and next, with the current position and total length on either side, a draggable progress bar below and the title above. Scroll the mouse wheel over the play button to skip forward or back 10 seconds. When nothing is playing, it fades out or is hidden. It is not shown on the sign-in screen at startup.
- **Vinyl record**: The record label turns while music plays. When paused, it stops where it is and the tonearm lifts. It can be a single record, a record on a turntable, or a record sliding half out of its sleeve.
- **Audio spectrum** (in 1.0): adds Background plate.
- **Ring spectrum**: The spectrum bars form a circle. The middle can hold the cover, a solid circle or nothing.

#### Calendar and to-do (4)
- **Next event**: The next event in the signed-in user's calendar. Under the title are the start time and the place (in a few minutes, starting soon, in progress, tomorrow or a weekday, all day). It is not shown on the sign-in screen at startup.
- **Notifications**: A bell with an unread count badge. Below it are the application, time and title of the latest few notifications. It can show the body text. It appears only on the signed-in user's own lock screen.
- **To-do**: Write your to-do items on the Component data page and tick them off on the lock screen by tapping.
- **Note**: One note shared by the whole PC. Fill in its text on the Component data page. It can be paper, frosted glass or text only. After the text is changed, it shows the date of the change.

#### System status (8)
- **Battery** (in 1.0): No card is drawn on a PC without a battery.
- **Battery ring**
- **System monitor**: Usage of the processor, memory, graphics card and the disk Windows is on, shown as bars or small rings with a name and a percentage. The colour changes when usage is high. Items Windows cannot read take no space.
- **Performance chart**: Chart lines for the last minute of processor, memory and graphics card usage, one small chart for each, or all three lines in one large chart.
- **Network**: A connection icon (Wi-Fi in four signal levels, wired, mobile network, with a warning when there is no internet), the network name and the connection state.
- **Status bar**: A row of small icons: waiting for a restart to finish an update, notifications, Do not disturb, Caps Lock, input method, network, volume, battery. Each icon can be switched on or off on its own and takes no space when it does not apply.
- **Input status**: The current input language in a keycap-style box. A warning colour shows when Caps Lock is on. It is also shown on the sign-in screen at startup.
- **User card**: A round account picture (the initial of the name when there is no picture), the account name and a greeting. You can write the greeting yourself. The default is Welcome back. It is not shown on the sign-in screen at startup by default. Turn on Show a generic greeting on the sign-in screen to show a generic picture and Hello.

#### Text and greetings (4)
- **Greeting**
- **Text**: A large title with a small subtitle that you write. The title can be solid, outlined or gradient. Text beyond the maximum width is truncated, scrolled or wrapped.
- **Contact details**: One line, “If you find this computer, please contact me”, with a phone number, an email address and a line of custom text below it. Fill them in on the Component data page; there is one set for the whole PC. It is not shown when all three are empty. Suited to laptops.
- **Daily quote**: A line of classical Chinese poetry, a classical Japanese waka or English verse, by lock screen language (all public-domain works), with the author and source. The line changes every day, and each line appears once per cycle. You can also write your own lines on the Component data page, to show only yours or to alternate with the built-in ones every other day.

#### Pictures and decoration (3)
- **Photo frame**: Shows one photo you choose. The frame can be rounded, circular or Polaroid-style, tilted slightly by 3° by default. Nothing is shown when no photo is chosen.
- **Viewfinder**: Corner marks around an area whose size you can adjust. They can be plain corners, corners with a scale, or square brackets. A custom label and a slowly blinking red dot can be added at the top left. A crosshair can be added.
- **Gradient overlay**: One colour fading out from an edge of the screen. The extent is calculated as a share of the screen.

#### Controls (2)
- **Volume**: A speaker icon (tap to mute), a slider (drag, tap or scroll the wheel to set the system volume) and a percentage. It can show the output device name, and a second slider for the volume of the theme's background music. The slider can be pill-shaped.
- **Brightness**: Sets the brightness of the built-in display. It is not shown on a PC without a built-in display. The slider can be pill-shaped.

#### New default look
- Small information components are dark acrylic cards by default: the picture behind is blurred and more saturated, with a thin bright edge, a highlight along the top and a soft drop shadow. Large clocks and large numbers have no plate by default.
- Fill of the background plate has four options: Acrylic, Clear glass, Light acrylic and Solid.
- Every built-in component can turn on a reflection (off by default). Its direction, strength, fade length, spacing, perspective angle and blur are adjustable.
- Text effects: outline and glow. Gradient text keeps its shadow and glow.
- Automatic colours (when a theme is created from a wallpaper, and when the wallpaper is changed) change only the colours of the text and shadows. Cards are left as they are.
- The settings app's preview also draws the glass effect, and it changes along with a video or web wallpaper moving beneath it.

#### Languages
- Component names, descriptions, settings and text come in four languages: 简体中文, 繁體中文, English and 日本語. Clock language in Settings is renamed Lock screen language, and it also decides which language component text uses. When a component has no translation for that language, it is shown in the component's own language.
- Component cards in the Components page show the component description (up to four lines; hover to see all of it).
- When the lock screen language is English, Chinese characters in components are shown in Chinese letterforms, according to your Windows language list, instead of falling back to a Japanese font.

### Direct interaction on the lock screen

Buttons and sliders on the lock screen respond directly to taps and drags. You can skip a track, change the volume or brightness and tick a to-do without unlocking first. None of this wakes the lock screen to the password screen.

- **Settings › Components › Interactive lock screen content** (on by default): A click or tap on interactive content (a component's buttons, a web wallpaper with interaction turned on) carries out its action and does not wake the lock screen. When it is off, a click anywhere wakes the lock screen, as in 1.0.
- A click outside interactive content still wakes the lock screen. A swipe up from the bottom edge of the screen with touch or a pen always wakes it. Any key on the keyboard still wakes it.
- When the screen is off, the first key press or click only turns the screen on. It does not go straight to the password screen.
- The volume keys and media keys no longer wake the lock screen. They are passed straight to Windows to change the volume or control playback.
- Components can control playback (play, pause, skip, drag the position), change the system volume and mute, and change the brightness of the built-in display. Playback control is available only when the signed-in user locks their own account.
- A component can have several pages. It can take over a key (for example, to turn a card). All components together can take over a key at most once per lock. After that, any key wakes the lock screen as usual. Esc, F11, Fn, key combinations and the volume and media keys are never taken over.
- Components give feedback when the mouse hovers over them and when it is pressed.
- The lock screen preview in the settings app works like the real lock screen: you can press, hover and drag components. The battery, now playing (with title and cover), keyboard, account and network shown in the preview are real data from this PC.
- **Settings › Sound › Component sounds** (off by default): When on, components can play short sounds, such as key sounds and hourly chimes. Nothing plays while the screen is off.

### Theme rotation

Add several themes to a rotation list, and the lock screen changes theme automatically at a time interval, at every lock or by time period. The background of the sign-in screen changes with it.

- **Rotation list**: In the theme library, open a theme's menu and choose Add to rotation, or choose Add themes… in the rotation settings. The list can be reordered by dragging, and themes can be removed. With two or more themes in the list, rotation runs. No separate switch is needed.
- **When to switch**: At an interval (5 minutes at the shortest); every time the screen locks (the next theme is shown at the next lock or at startup); when a period begins.
- **Order**: In list order, or shuffled (each theme appears once, then the order is shuffled again).
- **By time period**: You can add several periods. Each has a start time, an end time and the days it repeats (every day, weekdays, weekends, or chosen days of the week). It can cross midnight, or run all day. Each period has its own list of themes: with only one theme, that theme is fixed; with several, they rotate within the period. Each time the period comes round, it carries on from where it stopped last time. Outside the periods, the main rotation list is shown (Other times).
- **The rotation bar at the bottom of the theme library**: When collapsed, it shows when the next switch is and which theme comes next. When expanded, you can manage the list. A separate Rotation settings page manages all the lists.
- Switching happens only while a user is signed in and the PC is not locked. The sign-in background for the theme switched to is prepared in advance.
- If you choose by hand a theme that is not in the rotation list, rotation pauses. Choosing the same theme again also counts as a manual choice.

### Sound: background music, greeting, crossfade

#### Background music
- The theme page has a new Background music section. The source can be Theme music, Wallpaper video audio or None, or Choose audio file… to use your own music. Each theme has its own volume.
- Background music plays up to the password screen and fades out when you reach the desktop. With several displays, only the background music of the theme on the main display plays.
- The lock screen preview in the settings app also plays the theme's background music.
- Video sound in Settings is renamed Background music. Mute while other audio plays still works.

#### Greeting
- The theme page has a new Greeting section. When it is on, each time you sign in or unlock and reach the desktop, one of the sounds you added plays at random, and the same one never plays twice in a row. Each theme can have up to 16 sounds. You can preview them, and the volume is set separately.
- **Settings › Sound › Greeting** is the main switch. Nothing plays while Windows is muted.

#### Sharing with theme packages
- A theme package can carry the background music and greeting sounds, which are packed in when you export. In an imported theme, the greeting is off by default. Turn it on in the theme page when you need it.

#### Loop crossfade
- When a video wallpaper reaches its end and returns to the start, the end fades out and the start fades in, and the video's audio crossfades in step, so the seam cannot be heard. A background music file does the same when it loops.
- The default is 1 second, the longest is 5 seconds, and it takes at most one third of a loop. Set to 0, it jumps straight back to the start, which suits a video that loops seamlessly by itself.

### Editing themes

- **Up to 64 components per theme** (8 in 1.0).
- **Rotation**: A component panel can be rotated. Drag the knob above the panel, and hold Shift for steps of 15°. You can also enter an angle in Coordinates. Glass, plate, spectrum and scrolling text all rotate with it.
- **Component order**: Bring to front, Bring forward, Send backward and Send to back. You can also drag the handle in the component list. A newly added component goes on top.
- **Adding components on the theme page**: A component list beside the stage can be filtered by category. When you hover over a component, the preview shows where it will be placed.
- **Photos**: Components such as the photo frame can use your own photos (PNG, JPEG, GIF, WebP, BMP; AVIF and HEIC also open once the Microsoft Store extensions are installed). A theme can use up to 16 different photos. When you remove or replace a photo in a theme and no other theme uses it, it is deleted from the PC at once. Undo brings it back. When you export a theme, you are asked whether to include the photos. If you do, everyone who receives the package can see them.
- **Focus**: When a wallpaper fills the screen with Fill but the screen and wallpaper have different proportions, click or drag in the preview to set a focus. Cropping keeps this point near the centre of the picture where it can.
- **Picking a colour from the preview**: Each colour and gradient stop has an eyedropper beside it. When you press it, the preview freezes (videos, web wallpapers and animations also freeze) and shows a magnified view of the pixels under the pointer. Click to pick a colour.
- **Automatic colours**: When you create a theme from a video or a picture, the colours of text and shadows are chosen from how light or dark the wallpaper is where the components sit. When you change the wallpaper later, any colour you have not changed by hand is chosen again for the new wallpaper.
- **Favourites**: Mark a theme as a favourite from the theme menu or with the heart icon beside the current theme. Favourite themes are listed first.
- **Export preview**: Export preview… in the theme menu makes a cover JPEG (under 1 MB) and a short 1080p video with the theme's sound, matching the lock screen. A theme that uses a plug-in wallpaper cannot export a preview.
- **Importing font files**: Choose Import font file… at the top of a component's font list. TTF, OTF and TTC are supported (up to 32 MB per file). The font search box matches any part of a name. The new **Settings › Fonts** lists all imported fonts and the themes that use them, and you can delete them. A theme package can carry the font files (choose to include them when you export).
- **Places**: Components that need a place (World clock, Sunrise and sunset and others) can search for a city by name (about 40,000 cities from GeoNames are built in, with names and time zones in four languages), or take latitude and longitude. The sources are listed under **Settings › About › Data sources**.
- **Redesigned properties panel**: Each section is shown as a card. Only the settings that the current options use are shown. Long labels wrap automatically. Adjustments is renamed Properties, and the panel's horizontal and vertical position is called Coordinates.
- The panel of any format 2 component can be moved, scaled and rotated, even if the component's author has not provided the settings for it.

### The Components page and the Component data page

The pages at the top of the settings app change from Themes / Discover / Settings to **Themes / Component data / Components**. Settings moves to a gear button at the right end.

#### Components
- Lists every installed component. By default, built-in components come first, by category, then imported components, by name. You can filter by category and by source (Built-in, Installed on its own, Installed with a theme, Installed with a plugin), search, and sort by name, date added or number of uses.
- On the right are the component's details: preview, author, description, permissions, the themes that use it, Add to theme… and delete.
- **Troubleshooting**: The component script's log and the most recent crash record can be viewed and copied. A script is disabled after 3 crashes or timeouts in a row, until the component is updated.
- When you delete a theme, components installed on their own are kept.
- Import… now first asks whether to import a **theme** or a **component**. Double-clicking an `.alcomp` component package file also imports it. When an import is refused, the reason is given in the display language, with details for the author.

#### Component data
- Some components need you to fill in content (to-dos, notes, contact details, your own quotes, server addresses, access tokens and so on). All of it goes on the Component data page. The left side lists the themes in the theme library, and the right side shows cards for that theme's components.
- The content of this page is **shared by all users of this PC and is also shown on the sign-in screen at startup**. A token you enter is stored encrypted and is not shown again after it is saved. Only the component's background script can read it.
- **Lock this page**: Once locked, opening this page needs administrator rights. This suits a PC shared by a family.

### What components can do now

- **Read personal information** (shown only when the signed-in user locks their own account): notifications in the notification centre, the next event in the calendar, whether Focus or Do not disturb is on, the account picture, and the album cover of what is playing. The data is read through Windows' public interfaces and is shown only on that user's own lock screen.
- **System status**: processor, memory, disk and graphics card usage; uptime; whether a restart is pending; network state, type, name and signal; Caps Lock and input method; system volume, mute, output device and brightness. The lock screen reads this data only when a component uses it.
- **Time zones and places**: A component can show the time in any time zone. Places come with a time zone and names in four languages.
- **Pictures and animation**: A component can show pictures and SVG, play GIF, APNG, animated WebP and Lottie animations, and draw charts.
- **Networking**: While the screen is locked, a component can fetch data from addresses it has declared (for example news headlines or calendar subscriptions), or connect to a WebSocket. It can also connect to programs on this PC (declared ports on `localhost`, `127.0.0.1` and `::1`). The main switch is **Settings › Components › Allow components to use the network** (on by default). When it is off, no component uses the network. **Components on the sign-in screen at startup never use the network.**
- **Permission review before installing**: When you install a component (or a theme that contains components) that reads personal information, controls playback or volume, takes over keys, plays sounds, uses the network, runs scripts or can be called by other programs, Review component permissions opens first and lists each item. For a component that uses the network, it lists every address and says it “may collect information through them”. The explanation the component's author wrote for each permission sits behind the “⋯” button. It is marked as the author's own words and kept apart from AnimeLogon's own explanation.
- **Isolation**: A component's scripts run in an isolated process and cannot reach your files or other applications. Networking also goes through a separate restricted process and can reach only the addresses the component declared. A component cannot turn the screen off.
- **Components cannot bring the lock screen down**: The lock screen is guaranteed to draw and to wake promptly on a key press. When components fall behind for 5 seconds in a row, the lock screen hides the few that take the longest for that lock. After waking, components stop computing, and the exit animation always stays smooth.

### Plug-ins

A plug-in can draw the whole lock screen with its own program, and can take over the sign-in screen after waking, for example with a character you can interact with. **A plug-in runs with the highest system privileges. Install only plug-ins you fully trust.**

- **Installing**: **Settings › Plug-ins › Install a plug-in**, or double-click an `.alplugin` file. Each plug-in is installed only once: the same version is skipped, a higher version updates in place and a lower version is refused. Installing a plug-in always asks for administrator rights separately.
- **Install warning**: It lists each point: the plug-in will Run with full privileges (as SYSTEM, which can reach and change everything on the PC), Read input on the sign-in screen (including passwords and PINs) and has an Unverified source (the name, version and author are all supplied by the plug-in, and AnimeLogon cannot verify them). You must tick I trust where this plug-in comes from to continue, and only then does the UAC prompt appear. Every update warns again.
- **Plug-in management** (Settings › Plug-ins): Each plug-in shows its version, size, install date, author (marked as the plug-in's own claim, not verified), the result of its last run, a switch that decides whether it runs, and View log, Update from file… and Uninstall…. A plug-in that errors on the lock screen 3 times in a row is paused and shows only a still picture until a new version is installed.
- **Integrity check**: Before each start of the plug-in's program, its files are checked against what was recorded at install time. If they have been changed, it does not start.
- **One plug-in, one theme**: Installing a plug-in creates a theme automatically. This theme cannot be copied or exported, and deleting it uninstalls the plug-in. A plug-in can bring its own themes, components and fonts.
- **Theme page**: Lists the options the plug-in provides. The preview is drawn live by the plug-in's program, and the character is shown in front of the components. In the lock screen preview, after waking you can see the sign-in screen the plug-in draws. There is a sound switch, and you can interact with the character using the mouse.
- **Sign-in screen widgets**: A plug-in can draw widgets on the sign-in screen that you can place, such as a character. The theme page has two pages, Lock screen and Sign-in screen. On the Sign-in screen page, widgets can be dragged and scaled like components. The same widget can be added several times, each with its own options.
- When a display is disconnected and then reconnected in its old layout, plug-ins and web wallpapers carry on playing and do not start again from the beginning.

### Lock screen, sign-in background and system

- **The sign-in background now uses each account's own lock screen picture**: The lock screen picture of a signed-in account is set to the current theme's picture, and Windows Spotlight is turned off for that account. If another program changes the lock screen picture, it is changed back within 1 second. After a theme change, a new background is made at once. When you turn off Enable AnimeLogon or uninstall, the lock screen pictures and Windows Spotlight of all accounts are restored: at once for signed-in accounts, and at the next sign-in for the others.
- **Keep the display on while locked** (Settings › Lock screen, off by default): Windows turns the screen off about 1 minute after locking. You can choose Always or Only when plugged in.
- **Return to the lock screen from the password screen** (Settings › Lock screen, Never by default): After waking, if there is no keyboard, mouse, pen or touch input within the time set, the lock screen picture is shown again.
- **Show the sign-in screen after a restart** (Settings › General, on by default): After a restart for a Windows update or other reasons, the PC no longer signs in automatically and then locks. It shows the sign-in screen first. When it is off, Windows' sign-in options decide. This is a system setting and is restored to its old value when you turn off AnimeLogon or uninstall.
- **Graphics card** (Settings › Performance › Graphics card): The default is Same as Windows, that is, the card chosen for AnimeLogon in the Windows graphics settings. You can also choose a card directly. The lock screen, the sign-in screen at startup and the settings app's preview all use it.
- **Install to another drive**: The setup wizard has a new drive choice. When installed on the drive Windows is on, the program is in `C:\Program Files\AnimeLogon` and the theme library is in `%ProgramData%\AnimeLogon`. When installed on another drive, the program and the theme library are both in `<drive letter>:\AnimeLogon`, and only administrators can change them. Removable drives, network drives, FAT32 and exFAT drives, and drives that BitLocker does not unlock automatically at startup cannot be chosen, and the wizard says why. A silent install can use `--drive <drive letter>`.
- **The settings window asks for administrator rights only once**: A settings window shows the UAC prompt once from opening to closing, and later imports, deletions and changes do not ask again. Installing a plug-in, and entering an administrator password from a non-administrator account, still ask each time. After the UAC prompt ends, the settings window comes back to the front.
- **Check for updates** (Settings › About, on by default, set separately for each account): When the settings window opens, it asks GitHub and GitCode whether there is a new version. Only the program name and version number are sent. When there is one, it says so and gives a download address that this PC can reach and that already has this version.
- **Diagnostic information** (Settings › About › Diagnostic information › Export…): Saves the version, system, displays, graphics card, services, the changes made to Windows, the exit codes of recent lock screens, settings.ini, the theme list and the end of the log as one .zip, to attach when reporting a problem. User names and account names in paths are removed. It contains no pictures or videos and is not sent anywhere.
- **WebView2 installs automatically**: On Windows 10 without the WebView2 runtime, the setup program installs it (this needs an internet connection, and Microsoft's signature is checked first).
- **Settings file protection**: When settings.ini cannot be read (for example, because another program has it open) or would grow beyond 256 KB, the settings window and the tray do not overwrite it. They show what was last read, undo the change and tell you. The setup program also does not overwrite a settings file it cannot read.
- **Uninstalling deletes data as well**: The settings, folders and sandbox configuration left in each account are all cleaned up. For an account that is not signed in at the time, the cleanup happens at its next sign-in.
- **Reporting security problems**: Report a security vulnerability privately through GitHub, or email security@animelogon.com (see SECURITY.md in the repository).
- File associations now include `.alcomp` (component packages) and `.alplugin` (plug-ins).

### Video import and performance

#### Importing video
- A suitable H.264 video is copied as it is, without re-encoding: the import is faster and loses no quality.
- 10-bit video (for example AV1) is transcoded on the graphics card, and no longer goes back to the processor for the whole conversion.
- Full-range (0–255) video shows its colours as in the original. Before, black and white were darkened or brightened. Full range is also kept when re-encoding.
- 60 fps WebM (VP9) video is transcoded at 60 fps and is no longer mistaken for 30 fps.
- Transcoding runs in a low-priority child process and no longer slows the PC. If the graphics driver crashes while encoding, transcoding switches to the processor automatically, and the import does not fail.

#### Performance
- **Wallpapers and components have separate frame rates, for three power states**: Settings › Performance › Frame rate has three columns, On mains power, On battery and Energy saver, and one row each for wallpapers and components. For wallpapers you can choose a number of frames, Match the display or Pause wallpaper (background music also stops while paused). Pause animation for components can be chosen only in Energy saver. Defaults: 60 frames on mains power, 30 frames on battery, and wallpaper and component animation paused in Energy saver. The Windows 11 energy saver switch is also recognised.
- **Components are redrawn only when needed**: A component is recomputed only when data it actually read has changed. A panel with no change reuses the image it last drew. Animations that only move, rotate, scale or fade are done when compositing, and no longer lay out and draw again on every frame. The lock screen's processor use drops a great deal as a result.
- The settings app starts faster: the theme library's thumbnails are read at startup, and a video's first frame is saved, so the video is no longer decoded again each time.
- Wallpaper blur across displays is continuous at the seam between screens, including screens stacked vertically.

### Web wallpapers

A web page can now be a lock screen wallpaper. A Wallpaper Engine web wallpaper can be imported directly, and so can any web folder that has an `index.html`. They are drawn live on the lock screen and on the sign-in screen at startup.

#### Import
- **Import from Wallpaper Engine**: The Wallpaper Engine dialog under Import… › Theme lists video wallpapers and web wallpapers together. The Type column says Web. You can choose several at once, and each becomes a new theme with a clock. Wallpapers of the scene and application types cannot be imported, and the dialog says how many there are.
- **Import from a folder**: Import… › Theme › Web wallpaper (folder), then choose a folder that contains `index.html` or `project.json`. The whole folder is copied into the theme library, so it does not matter if the original folder is deleted afterwards.
- On import, the page is first drawn in the background to make a still picture. If nothing is drawn within 15 seconds, the wallpaper's own preview image is used instead.
- On import there is an Interactive switch (off by default). You can change it later on the theme page.

#### Use
- The lock screen and the sign-in screen at startup first show the still picture. When the page is ready, the live picture fades in. The still picture is the first frame with content after the page loads. On the theme page, you can set what the preview shows now as the theme's still picture.
- **The wallpaper's settings appear as they are on the theme page**: The colours, switches, drop-down options, text and sliders defined by the Wallpaper Engine author appear in the Wallpaper section of the theme page. Labels are shown in the display language (when the wallpaper provides it), and a change takes effect in the preview at once.
- When a wallpaper asks for a picture, a video or a sound, you can choose your own file (pictures PNG, JPEG, GIF, WebP, BMP; videos MP4, WebM). The file is kept in the theme library.
- **Interactive**: When it is off, a click on the wallpaper wakes the lock screen. When it is on, a click goes to the wallpaper and does not unlock. Any key unlocks, and with touch or a pen you swipe up gently from the bottom of the screen. Components sit above the wallpaper, and a click on a component goes to the component.
- **Sound and music**: A web wallpaper that has sound plays it on the lock screen, following the switches and volume in Settings › Sound. A wallpaper that moves to music receives the sound as it does in Wallpaper Engine (left and right channels separate). On the lock screen and in the settings app's preview, it moves with the sound this PC is playing. When Show what's playing is on, a web wallpaper on a signed-in lock screen can also receive the title, artist, album, cover and progress of what is playing.
- What a page stores in localStorage is kept until the next time it is shown.
- When the screen is off or the preview cannot be seen, the page is frozen and uses no power. A web wallpaper does not keep the screen on and does not stop the PC from sleeping.
- When a web wallpaper cannot be shown on the lock screen, the still picture is shown instead this time. The theme page explains why and offers Retry. After 3 failures in a row, it is disabled and only the still picture is shown.
- A theme with a web wallpaper can be exported as `.altheme` to share (up to 1 GB).

#### Security
- The page runs in a sandbox that AnimeLogon starts for it: it **cannot use the network**, cannot read or write any file except its own, has its own desktop, and uses at most 3 GB of memory and half of the processor. The temporary files of each run are kept on the install drive and deleted when the run ends.
- Pages are drawn with the long-term support branch of the Chromium Embedded Framework (CEF). When a high-severity Chromium vulnerability that is being exploited in the wild is fixed in that branch, a 1.1.x patch release comes out within two weeks.

#### Limitations
- H.264 and HEVC video and AAC audio inside web pages do not play (CEF does not include these patented codecs). The import tells you how many such files there are, and the page is shown without them.
- There is no network access, so a wallpaper that depends on online content (online weather, online pictures and so on) cannot get that content on the lock screen.
- The still picture is drawn on the largest screen of the PC where it was imported. On a screen of a different size or scale, the size and position of text may jump when the live picture fades in.

### For creators and developers

#### Component format 2
- **ALC (HTML/CSS-like syntax)**: Each top-level `<div>` is a panel. Layout uses flexbox and inline text. CSS selectors, cascade, inheritance, `var()`, `calc()`, transitions, keyframe animations and enter/exit animations, `backdrop-filter` (including acrylic), `background-clip: text`, `line-clamp` and text scrolling are supported. An unsupported property is reported as an error on its line, with a hint on what to write instead.
- **Template syntax**: `{#if}`, `{#each}`, `{@const}`, `{#key}`, with expressions in Lua syntax. One evaluation has a cost limit, so that one component cannot hang the lock screen.
- **Scripts**: UI scripts and background scripts (Lua 5.4) each run in a sandbox process with a resource budget. A crash or timeout is written to the log, and after 3 in a row the script is disabled.
- **Data**: Built-in objects include `Time`, `Battery`, `Media`, `System`, `Network`, `Settings`, `Feed`, `Store`, `Fetch`, `Locale` and `Pointer`. `Time.at(time zone)` reads the time in any time zone. `<store>` and `<var>` declare component data and per-placement variables. `<feed>` declares content that the user fills in on the Component data page, including tokens that are stored encrypted.
- **Settings**: Settings can form a tree (sub-settings under a switch, settings under an option that show only when it is selected, grouped cards, and ready-made groups for Entrance, Shadow, Reflection, Backdrop and Text effects), with up to 256 items per component. There are `<place>` (search for a city) and `<picture>` (a photo the user chooses) settings.
- **Languages**: `<meta lang description>` gives the component's language and description. `<strings>` holds the translation table. Use `t()` and `Locale` in markup and scripts.
- **Networking**: `<fetch id type url every>` declares a data source and fetches json, text, xml, rss, ics and images. Written inside `<var>`, it is a variable that holds the result. It can also hand the result to a UI script to tidy with `handler={function}`. Scripts can use `fetch` and WebSocket. Network addresses (including local ports) must be declared in `<permissions>`. At install time they are checked against the public suffix list, and a wildcard such as `*.com` is refused.
- **Permissions and interaction**: `<permissions>` lists the capabilities a component needs, with a description for each that is shown in the install review. Also `<button>`, `<slider>`, pointer events, `<keys>` to take over keys, and multiple pages. Scripts can call built-in methods such as `Media.pause()` and `System.setVolume(0.4)`.
- **Other**: pictures, SVG, GIF/APNG/WebP/Lottie, `<chart>`, `<sound>`, ring spectrum. `<import file>` splits a component into several `.alc` files. `<meta paused>` declares how it pauses in Energy saver.
- **Working with other programs**: Once a component declares `<namespace>`, programs on the PC can call it with `animelogon.exe call <namespace> <action> <text>` and receive the events it sends with `animelogon.exe listen <namespace> <event>`.
- All 42 built-in components are written in format 2. `parser builtin <id>` lists their source.
- Component packages have the extension `.alcomp`, and the source file is `component.alc`. Format 1 components (`.xml`) from 1.0 can still be imported and used as before.
- `skills/animelogon-components` in the repository is a skill for AI coding assistants. It includes the complete format reference and the CSS property table.

#### alc: the component development command line
- `alc new`, `alc dev` (draws the component on the desktop the way the lock screen does, reloads automatically on save, with a debug panel beside it), `alc check`, `alc pack`, `alc shot`, `alc app`, `alc doctor` and more.
- alc uses the parser `parser.exe` in the AnimeLogon installed on the PC (installed by the setup program from 1.1), so what it accepts is exactly what your installed AnimeLogon accepts. **alc needs AnimeLogon 1.1 or later.**
- After 1.1, alc is released separately (npm package `@animelogon/alc`).

#### Web wallpapers
- A folder with an `index.html` is a web wallpaper. It is compatible with the Wallpaper Engine web wallpaper interface: the properties in `project.json` become settings on the theme page, and the page receives the values through `applyUserProperties` as usual. Audio listeners and media listeners are provided the way Wallpaper Engine provides them.
- To make a wallpaper receive clicks only in some areas, call `window.animelogon.setClickableRegions`. If it is not called, the whole wallpaper can be clicked when interaction is on.
- In a theme package, a web wallpaper is `wallpaper.alweb` (the web files `web.pak` plus the settings `settings.xml`). A theme package can be up to 1 GB. The format is described in the README and the theme package reference.

#### Plug-in interface
- The interface is fully public: the `.alplugin` archive, `plugin.xml`, the plug-in program's command line, shared-memory frame supply, the wake hand-over and sign-in screen widgets. The documentation is in `skills/animelogon-plugins` (in English). Contract version `1`.
- A plug-in can bring both an x64 and an ARM64 program. AnimeLogon runs the one that matches its own architecture.
- Building from source also produces `plugin_check`, which checks and packages plug-ins.

### Fixes and small improvements

- **All four problems left over from 1.0 are fixed**: On Windows 10 without WebView2, the setup program installs it automatically. 60 fps WebM is no longer turned into 30 fps. Across displays, blur is continuous at the seam of vertically stacked screens. When Display language is set to Same as Windows, it really follows Windows, and it no longer becomes English after you uninstall with your data kept and install again.
- When you press play/pause quickly several times on the lock screen, the interface keeps up and ends in the state of the last press.
- After a display change, the lock screen lays out again within 3 seconds.
- The keyboard hook used for waking runs at the highest priority, so Windows does not drop it for responding slowly.
- The lock screen covers the screen faster.
- A component that appears after the lock screen is shown (for example when the theme or the displays change) has the latest data as soon as it appears.
- A component's hover and press positions use the coordinates carried by the mouse event, so they no longer drift when the pointer moves fast.
- The audio spectrum and component animations are bound by the frame rate limit and stay in step with the video wallpaper.
- A copied theme can show any built-in component.
- Overflowing text ends with an ellipsis. Scrolling text keeps its original colour, outline, shadow and gradient.
- Names that are too long in drop-down lists and font lists are cut with an ellipsis, and hovering shows the full name. In the Japanese interface, the properties panel no longer pushes out of its column.
- Files named after Windows reserved device names such as con, nul and com1 are always refused in components and theme packages, with an explanation.
- Importing scene wallpapers is still closed in 1.1. Scene wallpapers imported earlier can still be shown and adjusted.

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.0. Your themes, wallpapers and settings are kept. Adjustments you made to built-in components in 1.0 are migrated automatically, and positions and sizes stay the same.
2. **The clock, battery, now playing and countdown have a new default look**: The clock has no backdrop by default, and its date is above the time. The battery, now playing and countdown are acrylic cards by default. Options you changed in 1.0 stay as they were. To get close to the 1.0 look, turn on Backdrop for the clock and set Date position to Below the time in the component's properties. For the other three components, set Fill of the background plate to Solid. Text you had turned off individually in the 1.0 Parts list is shown again after the upgrade, except for the clock's three parts, the countdown's number of days and “Today”, the battery percentage and the title in Now playing. Examples are the countdown's “days”, the battery's time remaining and the artist in Now playing. You can turn them off under Content in the component's properties. The countdown's prefix and unit can only be turned off together (Prefix and unit).
3. **The upgrade adds two system changes, and the setup program does not ask again**:
   - Show the sign-in screen after a restart is on by default: after a restart for a Windows update, the PC no longer signs in automatically and then locks, but shows the sign-in screen first. You can turn it off in Settings › General.
   - The lock screen picture of a signed-in account is set to the current theme's picture, and Windows Spotlight is turned off for that account.
   - Both are restored when you turn off Enable AnimeLogon or uninstall.
4. **Some defaults have changed**: On battery, wallpapers and components default to 30 frames. In Energy saver, wallpapers (and background music) and component animation are paused by default, and the Windows 11 energy saver counts too (Windows may turn it on by itself when the battery is low). Interactive lock screen content, Allow components to use the network and Check for updates are on by default. All of these can be changed in Settings.
5. **Themes exported from 1.1 may not import in 1.0**: A theme that uses new features (web wallpapers, new built-in components, format 2 components, more than 8 components, focus, background music, greeting, fonts, photos and so on) shows “This theme needs a newer version of AnimeLogon” or “This file isn't a valid theme package (.altheme)” in 1.0. When you share a theme, ask the other person to upgrade to 1.1.
6. **To go back to 1.0**: Uninstall 1.1 first, then install 1.0. If you install 1.0 over 1.1, the system changes 1.1 made are not restored.
7. **Changing drives**: An upgrade does not change the drive. To move the program and the theme library to another drive, uninstall first (you can choose to keep your themes), then install again on that drive. The themes you kept stay on the original drive.
8. **The installer is bigger**: Because it includes the web wallpaper runtime for two architectures, the setup program is about 331 MB (1.0 was about 36 MB), and the web wallpaper runtime takes about 355 MB once installed. The last step of the installation warms up the runtime, so it takes a little longer.

### Known issues

- The programs are not code-signed. If Windows shows "Windows protected your PC", select **More info › Run anyway**.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper or a theme with many components may fall short of the frame rate set; try a 1080p video or fewer components.
- The ARM64 version has run only in a virtual machine.

## 1.0.0

Released 2026-11-15 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.0.0)

### New

- Redesigned settings app. A theme's page shows a preview on the left and its settings on the right; components can be dragged in the preview, snap to edges, anchors and other components, and resize from a corner.
- Display languages: 简体中文, 繁體中文, English and 日本語, following Windows by default.
- Setup and uninstall wizards. The setup program is a single file; nothing to extract.
- The default theme is a video of soft violet hills that comes with the setup program.
- System tray icon: click it to open the settings, right-click it to switch between recently used themes.
- Import video wallpapers from Wallpaper Engine, several at a time.
- Double-click a .altheme file to import the theme package.
- Wallpaper brightness and blur.
- Audio spectrum component that follows the sound the PC plays, and the wallpaper video's sound on the sign-in screen at startup. Style, direction, number of bands and a gradient of up to eight colours can be set.
- Components can show or hide each of their parts, and have a rounded background and panel opacity; the backdrop and shadow have a strength setting.
- Components can extend past the edge of the screen; the part outside is not shown.
- **Apply to other themes…** copies the current theme's components to the themes you choose.
- Multiple displays: **Other displays on the lock screen** is either **Wallpaper only** or **Clone**, which shows the components on every display, sized for its resolution. While Windows asks for the password on one display, the others show a blurred wallpaper by default; change it under **Settings > Displays > Other displays while signing in**. The settings show each display's name and position, and update when a display is connected or disconnected.
- **Mute while other audio plays**: the lock screen video's sound stays muted while other apps play audio.
- The lock screen preview shows the real battery level and what is playing.
- A pen or touch tap also wakes the lock screen.

### Changed

- Importing a video encodes it on the graphics card, which is faster and uses less memory; without a graphics encoder it uses the processor.
- Scene wallpapers cannot be imported for now. Scene wallpapers imported in 0.1.0-alpha still show and can be adjusted.
- The release is a single setup program instead of zips.
- The licence is now the Mozilla Public License 2.0. The component guide and its examples are under the MIT License.

### Fixed

- The lock screen no longer covers what Windows shows while shutting down, restarting or installing updates.
- When the lock screen program exits unexpectedly or stops responding, the Windows sign-in screen is shown.
- After the lock screen is woken, switching user shows the Windows sign-in screen in the new session instead of playing the video again.
- Importing a long, high-resolution video could fail for lack of memory.
- **Installed apps** shows the correct version.
- Opening the settings for the first time after installing no longer brings up "Windows protected your PC".
- Importing failed when the user folder had been moved with a directory junction.
- When an upgrade fails, the installed version runs again.
- The setup program loads DLLs only from the Windows system folder.
- The `licenses` folder in the installation folder now includes the licences of the npm packages used by the settings app.

### Known issues

- The programs are not code-signed. PCs with Smart App Control turned on may block the setup program.
- On physical PCs it has been tested on one desktop with NVIDIA graphics and two displays; AMD and Intel graphics and laptops have not been tested. The ARM64 version has run only in an ARM64 virtual machine. Windows 10 was tested in a 22H2 virtual machine.
- While AnimeLogon is installed, Windows Spotlight and lock screen widgets are unavailable, and the lock screen picture cannot be changed in Windows Settings. Turning off **Enable AnimeLogon** in the settings, or uninstalling, restores them.
- With **Span across displays** and wallpaper blur, the blur is not continuous across the seam between displays placed one above the other.
- A display connected through a different port or dock is treated as a new display, and the theme chosen for it alone no longer applies.
- Theme packages exported by 1.0.0 may not open in 0.1.0-alpha.
- The 繁體中文 and 日本語 text has not been reviewed by native speakers.

## 0.1.0-alpha

Released 2026-11-02, the first preview · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v0.1.0-alpha)

### Features

- Shows a theme on the lock screen and on the sign-in screen at startup; a key press or click brings up the Windows sign-in screen
- Wallpapers: videos, pictures, and layered HLSL and Lottie scenes
- Widgets: clock (with styles and per-element adjustments), battery, now playing, countdown
- Theme library: apply, customize, import and export themes (.altheme)
- Multiple displays: a theme per display, or one spanning all of them

### Known issues

- The programs are not code-signed. Unblock the zip before extracting it; otherwise Windows shows "Windows protected your PC" (select **More info** > **Run anyway**), and may ask again when the settings are opened after installation. PCs with Smart App Control turned on may block them.
- Fully tested only in virtual machines so far. Physical PCs, multiple displays and ARM64 devices have not been tested much.
- While AnimeLogon is installed, Windows Spotlight and lock screen widgets are unavailable, and the lock screen picture cannot be changed in Windows Settings. Uninstalling, or turning off **Enable AnimeLogon** in the settings, restores them.
- **Installed apps** shows the version as 0.1.0.
