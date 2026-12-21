# Privacy Policy

**Last updated: December 2026**

BanyanOS (an experimental fork based on VineOS) is a free, open-source Android app. This policy explains what data
it handles and, just as importantly, what it doesn't.

## Summary

BanyanOS does not have user accounts, does not run analytics or crash
reporting, does not display ads, and does not send your data to BanyanOS
project maintainers or any third party. Everything the app stores lives on
your device. The source code backing every claim below is public at
[github.com/kuntal-devrat/BanyanOS](https://github.com/kuntal-devrat/BanyanOS).

## Data BanyanOS stores on your device

| Data | Where | Purpose |
|---|---|---|
| VM instance metadata (name, RAM/storage size, status) | Local Room database (`VineDatabase`) | Lets the app list and manage your instances |
| App settings (theme, language, default RAM, privilege mode, keep-alive, etc.) | Jetpack DataStore preferences | Remembers your configuration between launches |
| Per-instance settings, including the device identity values you enter for spoofing (brand, model, serial, Android ID, fingerprint) | Local Room database | Applies your choices inside that instance only |
| The in-app log (a memory buffer of recent events) and, only if you turn it on, a log file | App memory, and the app cache folder when file logging is on | Lets you and contributors diagnose problems |
| Downloaded ROM images and per-instance rootfs data | App-private storage (`context.filesDir`) | Runs the guest Android systems you create |

None of this leaves your device unless you explicitly export or share it
yourself (for example, saving logs or a diagnostic report and attaching it to
a bug report). A diagnostic report contains technical details about your
device and can include its build fingerprint, so read it before sharing.
Device identity values you configure are written into the guest instance
only. Apps inside that instance may send them to their own servers, which is
outside BanyanOS and this policy.

## Network requests BanyanOS makes

The only outbound network activity is:

- **Fetching the ROM manifest and downloading ROM images** you choose to
  download, from the BanyanOS ROM distribution (a SourceForge project, which
  redirects to a mirror), over HTTPS
- Standard OS-level requests (like DNS resolution) needed to make those
  connections work

The Wireless debugging setup talks only to the phone itself, over the loopback
interface, and a virtual machine instance exchanges data only with the app
over local channels. BanyanOS does not configure a network for a virtual
machine guest in this version, so such a guest has no connection of its own.
Container instances can use the phone's network, which is described in the
[usage guide](https://github.com/kuntal-devrat/BanyanOS-Documentation/-/blob/main/guides/USAGE.md).

BanyanOS does not phone home on startup, does not check for updates outside
what your app store or the GitHub Releases page already do, and does not embed
any advertising or analytics network calls.

## Permissions and why BanyanOS asks for them

| Permission | Why |
|---|---|
| Internet / network state | Downloading ROM images and checking connectivity before a download |
| Foreground service | Keeping a running VM instance alive while you use other apps |
| Post notifications | Showing the required foreground service notification, download progress, and the notification where you type the pairing code during Wireless debugging setup |
| Manage virtual machines, Use custom virtual machines | The two Android Virtualization Framework permissions that the Banyan Engine needs to run a ROM as a virtual machine. Android does not grant them by itself. You grant them once, with the setup in the app or with `adb shell pm grant` |
| Storage / media (scoped by Android version) | Reading ROM files you import manually, and future host-to-guest file sharing |
| Wake lock and Wi-Fi lock | Preventing the device from sleeping mid-boot or mid-download, and, only when you turn on Background keep-alive, while an instance runs |
| Ignore battery optimizations | Optional. Stops Android from freezing a running instance. BanyanOS only opens the system screen where you decide |
| All files access | Optional. Lets BanyanOS read ROM files and write exported logs on shared storage. Imports also work without it through the system file picker |
| Vibrate | Haptic feedback on touch input inside a running instance |

BanyanOS requests each permission only where the corresponding feature is
used, and none of them are used to collect data about you.

## Privileged access and the Terminal

BanyanOS uses root or Shizuku to run the container engine, to grant its own
virtual machine permissions, to apply the background tuning you ask for, and
to run the commands you type into the Terminal. The Terminal does not run
anything on its own.

The no-root setup uses the Wireless debugging client built into the app. It
pairs with the Wireless debugging service of your own phone with the pairing
code you enter, uses a key made for that one connection, runs the permission
grant, and deletes the key. Nothing in it leaves the phone. Command
output stays in the app and is discarded when you leave the screen unless you
copy, save or share it.

## Guest operating systems

Each VM instance runs a full, separate Android system image (a "ROM") that
you download and choose to run. Apps you install *inside* that guest
environment have their own privacy behavior, entirely independent of
BanyanOS and outside this policy's scope. Treat a BanyanOS guest like you
would any other Android device: review what you install into it.

## Root access (Magisk)

If you opt in to root support for an instance, you're granting elevated
privileges *inside that guest's sandbox*, not on your host device or
within BanyanOS itself. This is documented further in
[SECURITY.md](https://github.com/kuntal-devrat/BanyanOS-Documentation/-/blob/main/project/SECURITY.md#security-design-notes) and is off by default.

## Children's privacy

BanyanOS is a general-purpose systems tool and isn't directed at children.
It doesn't knowingly collect any data from anyone, of any age, since it
doesn't collect data at all in the sense this policy covers.

## Open source

BanyanOS is licensed under GPL-3.0. You (or anyone) can read the full source
at [github.com/kuntal-devrat/BanyanOS](https://github.com/kuntal-devrat/BanyanOS)
and verify every statement in this document directly against the code.

## Changes to this policy

If BanyanOS ever adds a feature that changes what's described here (for
example, an opt-in crash reporter), this document will be updated first,
and the change will be called out in the release notes for that version.

## Contact

Questions about this policy can be raised as a
[GitHub issue](https://github.com/kuntal-devrat/BanyanOS/issues). For
anything security-sensitive, use the process in
[SECURITY.md](https://github.com/kuntal-devrat/BanyanOS-Documentation/-/blob/main/project/SECURITY.md) instead of a public issue.
