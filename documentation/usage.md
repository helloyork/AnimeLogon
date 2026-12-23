# Using AnimeLogon

[中文](usage.zh-CN.md) · [Documentation](README.md)

## Lock screen

The lock screen appears when the computer is locked (<kbd>Win</kbd>+<kbd>L</kbd>) or started, and shows
the current theme. Any key or a click opens the Windows sign-in screen.

AnimeLogon does not record what is typed. The password box is Windows' own, and while it is shown every
key goes to Windows. A component can declare the keys it uses, such as the space bar. Each time the lock
screen appears, at most one press of such a key goes to a component. Wallpapers receive no keys. Plug-ins
are separate programs, and this section does not cover them.

## Themes

| Task | Steps |
|---|---|
| Apply a theme | Click it under **Themes**. |
| Import a theme | Select **Import… > Theme**. Sources: videos, pictures, scenes (`.alscene`), theme packages (`.altheme`) and web page folders. **Import… > Wallpaper Engine** lists its video and web wallpapers. The imported theme is applied immediately. |
| Edit the wallpaper and components | Select **Customize** on the theme. |
| Copy, rename or export a theme | Open **Edit** in the theme's menu. **Export theme package…** saves an `.altheme` file. |
| Create a theme in the Editor | Select **Create a wallpaper**. The Editor opens in a separate window, stores the work as a project and builds a theme from it. **Export theme package…** saves the project as an `.altheme` file for other computers. |

Double-clicking an `.altheme` file also imports it.

## Components

Components are added with **Import… > Component** or on the **Components** page. Double-clicking an
`.alcomp` file also imports it.

## Theme rotation

Rotation requires two or more themes under **Rotation**, at the bottom of the **Themes** page. Themes
switch at a set interval (5 minutes or longer), at each lock or by time period, and the sign-in screen
background switches with them. Switching takes place only while a user is signed in and the computer is
unlocked, except at the beginning and end of a time period, when the lock screen also switches while it
is showing.

## Language

**Settings > General > Display language** offers 简体中文, 繁體中文, English, 日本語 and **Same as
Windows**. The default is the language used in the setup program.

## System tray

Clicking the tray icon opens AnimeLogon; right-clicking it lists recently used themes. **Settings >
System tray** hides the icon and sets the number of themes listed.

## Network access

| When | Connects to | Purpose |
|---|---|---|
| The AnimeLogon window opens | GitHub and the GitCode mirror | Checks for a new version, and whether the Steam edition is on sale. Can be turned off under **Settings > About > Check for updates**. |
| **Discover** opens | GitHub and the GitCode mirror | Reads the message shown on the page. |
| A wallpaper is imported from Wallpaper Engine | Steam (`api.steampowered.com`, `steamcommunity.com`) | Reads the name of the Workshop item's author for the theme's credits. Sends the item's ID and the author's Steam ID. |
| A component with network access is on the lock screen | The addresses listed when the component is installed | Retrieves the data the component shows. What is sent depends on the component. |
| AnimeLogon is installed and Microsoft Edge WebView2 is missing | `go.microsoft.com` | Downloads Microsoft's installer. See [Changes to Windows](system-changes.md#installed-with-animelogon). |

The requests to GitHub and GitCode send only the program's name and version. AnimeLogon collects no usage
data. When a new version is available, the window links
to its setup program on whichever of the two sites is reachable.

Once the Steam edition is on sale and no new version is available, the title bar shows **Get the Steam
edition**, which opens its page in the Steam store. Closing it hides it for the rest of the day.
