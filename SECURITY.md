# Security policy

AnimeLogon installs a Windows service that runs as the local system account and draws the lock
screen and the sign-in screen. A flaw in it can let someone past the lock screen, or let a program or
a theme gain the rights of the local system account. Report such flaws privately, so that they are
fixed before they are known.

## Reporting a vulnerability

Use GitHub's private vulnerability reporting: on the repository's **Security** tab, select
**Report a vulnerability**, or open
<https://github.com/helloyork/AnimeLogon/security/advisories/new>. Only the maintainer sees the
report.

If you cannot use GitHub, email the report to <security@animelogon.com>.

Do not report a vulnerability in a public issue, pull request or discussion.

Reports in English or Chinese are welcome. Include:

- the AnimeLogon version, and the Windows version and edition;
- what an attacker needs to start with, such as a standard account, a locked computer in front of
  them or a theme someone imports, and what they gain;
- the steps, file or program that reproduce it.

## What happens next

- You receive a reply within 7 days.
- Within 90 days of the report, the flaw is fixed in a release, or a later date is agreed with you.
- The fix is published with a GitHub security advisory that credits you, unless you ask not to be
  named. A CVE can be requested for it.
- Keep the flaw private until the fix is released or 90 days have passed, whichever comes first,
  unless a later date was agreed.

There is no bug bounty.

## Supported versions

Only the latest release receives security fixes. Reports about the `develop` branch are welcome too.

## Scope

A flaw is in scope when it crosses one of these boundaries:

- **The lock screen and the sign-in screen.** Reaching the desktop, files, programs or settings from
  them without signing in.
- **Accounts.** A standard account, or a program running as one, gaining administrator rights or the
  rights of the local system account through AnimeLogon: its service, its lock screen, its elevated
  commands, its installer or its uninstaller.
- **Content made by others.** Importing a theme, component or wallpaper takes an administrator's
  consent, but that consent is to show it, not to run it with the system's rights. Content that runs
  code outside its sandbox, reads files it was not given, or crashes or hangs the lock screen is in
  scope.
- **Sandboxes.** A component's script or a web wallpaper's page leaving its app container, or
  reaching a network host it was not allowed.

These are not vulnerabilities:

- **What an installed plug-in does.** A plug-in (`.alplugin`) runs as the local system account and
  sees the password screen. Installing one is running a program with full rights, and AnimeLogon warns
  before it does. A way to install or change a plug-in without that warning and an administrator's
  consent is in scope.
- **What an administrator can do.** An administrator can change everything AnimeLogon does.
- **What a component draws or sends within its permissions.** A component can draw anything inside
  its area. A component allowed to use the network can send data to the hosts it lists.
- **Flaws in Windows, the Chromium Embedded Framework or Microsoft Edge WebView2.** Report them to
  their vendors. AnimeLogon shipping a version of the Chromium Embedded Framework with a known
  vulnerability is in scope.
