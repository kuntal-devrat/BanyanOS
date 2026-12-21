# User Agreement

**Version 1.0, effective October 2026. Applies to BanyanOS 0.1.0-pre-alpha and later (forked from VineOS).**

This agreement is between you and the BanyanOS project (the maintainers and
contributors of BanyanOS, together "we"). It covers the BanyanOS Android app, its
native engine, and the guest ROM kit. By finishing the first-run setup,
installing, building, or using BanyanOS you accept it. If you do not accept it,
do not use BanyanOS.

BanyanOS is free software under the GNU General Public License v3.0. Nothing
here limits the rights the GPL gives you over the source code. Where this
agreement and the GPL conflict about source code or redistribution, the GPL
wins. The [Terms of Service](https://github.com/kuntal-devrat/BanyanOS-Documentation/-/blob/main/project/TERMS.md) and the [Privacy Policy](https://github.com/kuntal-devrat/BanyanOS-Documentation/-/blob/main/project/PRIVACY.md)
are part of this agreement.

## 1. What BanyanOS does

BanyanOS runs one or more separate Android systems ("instances") on your device,
either as a virtual machine (through the Android Virtualization Framework or
crosvm) or by creating Linux namespaces and mounting a ROM image. The container
engine and crosvm need elevated privileges, which you provide through root or
through Shizuku. The Android Virtualization Framework needs a one time
permission grant that you give through ADB or Shizuku. Some apps need a
translation layer (Vine Translate) to run on phones that cannot execute their
code natively.

BanyanOS is experimental pre-alpha software. It can fail to boot a ROM, use a lot of battery,
memory or storage, and in the worst case disturb the host system. Read the
[Security notes](https://github.com/kuntal-devrat/BanyanOS-Documentation/-/blob/main/project/SECURITY.md) before enabling root in an instance.

## 2. Privileged access

- You decide whether BanyanOS gets root or Shizuku access. BanyanOS only uses it
  to start and manage the instances you start and, in the Terminal, to run
  commands you type yourself.
- The Terminal runs exactly what you enter, with exactly the privileges of
  the target you selected. Commands run as root or as the ADB shell user can
  damage your device or delete data. You are responsible for what you run.
- Shizuku and its forks are separate projects with their own licenses and
  terms. BanyanOS only talks to the service they expose.
- Do not run commands or scripts from people you do not trust.

## 3. Device identity settings (spoofing)

Instances can present a different brand, model, serial number, Android ID and
build fingerprint to the apps inside them. These settings exist for testing,
compatibility and privacy.

- You may use them only where doing so is lawful and allowed by the terms of
  the services you use.
- You must not use them to commit fraud, evade a ban or a security control
  you are not allowed to evade, impersonate someone, or defeat licensing,
  anti cheat or payment protections.
- Presenting a different device does not make an app or service treat you
  differently in a way you are entitled to rely on. Services may detect
  emulation anyway and may restrict or close your account. That risk is yours.

## 4. ROMs and the software you run inside instances

- BanyanOS ships no ROM. Whether you may download, build, modify or run a given
  ROM depends on that ROM's own license and source. That is your
  responsibility.
- Software you install inside an instance, and the accounts you sign in to
  there, are outside BanyanOS and governed by their own terms.
- Do not use BanyanOS to run software in a way its developer prohibits.

## 5. Acceptable use

You agree not to use BanyanOS to attack, probe or disrupt any system or person,
to access data you are not authorised to access, to distribute malware, or to
break the law that applies to you. You may not remove the license notices from
BanyanOS or misrepresent who wrote it.

## 6. Logs and diagnostic reports

BanyanOS keeps an in-app log and can save or share it, and can build a
diagnostic report. A report contains technical details about your device,
Android build, kernel, ABIs, Shizuku state and recent log lines. It can
include device identifiers such as the build fingerprint. BanyanOS never sends
it anywhere. If you attach one to a bug report, you decide what to share. Look
through it first.

## 7. No warranty

BanyanOS is provided "as is", without warranty of any kind, express or implied,
including merchantability, fitness for a particular purpose and
non-infringement. We do not promise that it will boot any given ROM, run
without errors, protect your data, or keep running in the background.

## 8. Limitation of liability

To the maximum extent the law allows, the BanyanOS maintainers and contributors
are not liable for any direct, indirect, incidental, special, consequential or
punitive damages, or for any loss of data, device damage, account action,
lost profit or lost time, arising from your use of BanyanOS or of anything you
run with it, even if we were told such damage was possible. Some places do not
allow these limits. In those places the limits apply as far as the law
permits.

## 9. Your data

BanyanOS has no accounts, no analytics and no advertising, and does not send
your data to us or to third parties. See the [Privacy Policy](https://github.com/kuntal-devrat/BanyanOS-Documentation/-/blob/main/project/PRIVACY.md) for
what it stores on your device and the network requests it does make.

## 10. Contributions

If you contribute code, translations or documentation, you license them under
GPL-3.0 (or CC BY-SA 4.0 for documentation where the repository says so) and
confirm you have the right to do that. See [CONTRIBUTING.md](https://github.com/kuntal-devrat/BanyanOS-Documentation/-/blob/main/project/CONTRIBUTING.md).

## 11. No affiliation

BanyanOS is an independent community project. It is not affiliated with,
endorsed by or sponsored by Google, the Android Open Source Project, the
Shizuku project or any device maker. "Android" is a trademark of Google LLC.

## 12. Changes and ending the agreement

We may update this agreement as the project grows. Material changes will be
listed in the release notes and the new text will be shown in the app. You may
stop using BanyanOS at any time by uninstalling it. Sections 7 and 8 continue to
apply after that.

## 13. Contact

Questions go to the [issue tracker](https://github.com/kuntal-devrat/BanyanOS/issues).
Security problems follow the process in [SECURITY.md](https://github.com/kuntal-devrat/BanyanOS-Documentation/-/blob/main/project/SECURITY.md).
