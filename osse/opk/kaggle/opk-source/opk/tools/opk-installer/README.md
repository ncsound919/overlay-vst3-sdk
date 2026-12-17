# OPK installer

Packages the MSVC release tree into one Inno Setup installer:

- every `VST3\Release\*.vst3` bundle goes to `{commoncf64}\VST3\<Name>.vst3`
- every `CLAP\*.clap` module goes to `{commoncf64}\CLAP\<Name>.clap`
- uninstall removes only the bundles it installed

The plugin list is read from the build tree, so the installer always matches
the binaries the fleet gate just validated.

## Build

```powershell
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
./tools/opk-installer/build-installer.ps1
```

The installer is written to `<workspace>\dist\OPK-Plugin-Suite-<version>-win64.exe`.
Version defaults to `OPK_VERSION_STRING` from `include/opk/version.h`.

Inno Setup 6 or 7 (`ISCC.exe`) must be installed. The script looks in
`%LOCALAPPDATA%\Programs\Inno Setup 7` first, then on `PATH`.

## Signing

Authenticode signing is optional and only runs when a certificate thumbprint
is supplied:

```powershell
./build-installer.ps1 -CertificateThumbprint <sha1> `
  -TimestampUrl http://timestamp.digicert.com
```

It signs each VST3/CLAP binary before packaging and the installer afterwards
with `signtool.exe` from the Windows SDK. Without a certificate the installer
is unsigned; Windows SmartScreen will warn.

## Decisions

- OPK is MIT (copyright Overlay365 LLC); `opk/LICENSE` is embedded and shown by
  the installer.
- The installer targets all users (Common Files), so it requires elevation.
- Authenticode signing is skipped until a certificate is supplied; see above.
- `AppPublisher=OPK` and the default Inno icon are placeholders for branding.
