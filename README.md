# XP Files

XP Files is an unofficial file manager for Symbian^3, Anna and Belle, published
by yeatse. It is a modified version of X-plore for Symbian by Lonely Cat Games,
which does not make, support or endorse it. The main changes are SMB drives, 7z
archives, and an interface and video player adapted to Symbian^3.

Download it from the [releases](https://github.com/yeatse/xp-files/releases). The
packages are unsigned.

The code is under the [Apache License 2.0](LICENSE). The projects in `S60v3` and
`Belle` build XP Files. The other projects still build X-plore. The text of the
original project follows.

X-plore for Symbian

![X-plore app on Symbian phone small screen](https://www.lonelycatgames.com/wp-content/uploads/x-plore/symbian-shot2.jpg)

What is X-plore for Symbian? It was once very popular file manager for then popular mobile phones with Symbian OS. 
It was developed since 2004, and was since then top tool for Symbian, until Nokia and Symbian died in around 2013.  
Currently X-plore continues to live as an Android application, but that's another story.

Developed and (c) Lonely Cat Games

Released to public domain in December 2015

Compiles under MS Visual Studio 2008  
Required environment variables:  
IM_SYMB_S60_SDK = path to Symbian 7.0 (2nd edition) SDK (Epoc32 folder)  
IM_SYMB_S60_3RD_SDK = path to Symbian 9.1 (3nd edition) SDK (Epoc32 folder)

The project file is located at LcgApps\src\X-plore.sln  
It is compilable for Windows PC and Symbian 2nd/3rd edition, and for Series 80 v2.0 (see below)  
UIDs and signing certificate are different from original X-plore, so it should not collide with official app.

## SMB drives and 7z archives on S60 3rd Edition

The project in `S60v3` builds XP Files 1.67 for S60 3rd Edition and later with an
SMB drive and 7z support. It uses the open-source UID `0xA000B86E` and updates
installations with that UID, including earlier releases named X-plore. It needs
only libraries that every S60 3rd Edition ROM has, not Open C. The Visual Studio
and Series 80 projects keep their existing features.

- Choose **Menu → Tools → Mount SMB drive**. Enter `host/share` for guest access
  or `user@host/share` for a password prompt. An optional domain and custom TCP
  port are supported, for example `smb://WORKGROUP;user@192.168.1.5:445/Docs`.
  Instead of the IP address, `host` can be the computer name. XP Files asks the
  local network for it by NetBIOS, LLMNR and mDNS, and then the DNS server.
- The last successful address and its password are filled in the next time.
  Turn on **Tools → Configuration → Mount SMB drive at startup** to connect by
  itself when XP Files starts, with the same access point. All of this is saved
  in the app's private `Explorer/smb.txt`. The password is only scrambled there,
  not encrypted, so anyone who can read that folder, for example on a memory
  card, can recover it.
- One SMB2/3 share appears as **S:** inside XP Files, or a free letter below S
  down to G. Browse, preview, copy in either direction or open files and
  archives there. Use **Tools → Unmount SMB drive** to disconnect. The mount
  lasts until unmounted or the app exits.
- Other Symbian apps cannot access this drive. For them, and to play sound and
  video, XP Files copies the file to a temporary folder. The copy is deleted when
  the player closes or when you return to XP Files.
- The transport uses IPv4, SMB 2.0.2 to 3.1.1 and NTLMSSP. While the server does
  not answer, a window counts the seconds and lets you cancel. After a lost
  connection the drive connects again when you use it next, and reading a file
  continues where it stopped. A file that was being written gives an error.
  Remote files must be smaller than 2 GiB. Attribute changes and setting remote
  timestamps are unsupported.
- Open a **.7z** file to browse, view or extract its contents like a ZIP.
  Choose **Menu → Zip / 7z → Copy to 7z** to compress a file, folder or
  selection. Keep the `.7z` suffix. The writer uses independent LZMA streams
  and supports empty files and directories. The reader also handles solid
  LZMA2 archives, encrypted archives, for which it asks for the password, and
  split ones, which you open with the part `.7z.001`. XP Files does not create
  encrypted or split archives. The 64 MiB heap limits the dictionary, and whole
  blocks with the BCJ2 filter, which must not be encrypted as well. Archives and
  files must be smaller than 2 GiB.
  The filename limit is 255 UTF-16 code units per relative path. Glyph display
  follows XP Files' normal font settings.
- The new texts are translated into all 26 languages of XP Files. They are in
  `S60v3/Lang` and get appended to `LcgApps/Lang/Explorer` for this build only.

### Building the SIS

1. Run `python3 S60v3/prepare.py` with Git available. It fetches pinned
   [7-Zip](https://github.com/ip7z/7zip) and [libsmb2](https://github.com/sahlberg/libsmb2)
   sources into `S60v3/deps`, adapts the 7-Zip type header for GCCE and builds
   `S60v3/out/Data.dta`. The two directories are generated and ignored by Git.
2. Copy the prepared checkout, including the generated directories, to a short
   path without spaces on the drive of the S60 3rd Edition FP2 SDK. Select the SDK
   with `devices -setdefault @S60_3rd_FP2_SDK_v1.1:com.nokia.s60` and check its
   path in `S60v3/build.bat`.
3. Run `S60v3\build.bat` from a Windows command prompt. Check
   `S60v3\out\build.log` and install the unsigned `S60v3\out\Xplore.sis`.
   A phone needs it signed for its capabilities or an installer that accepts
   unsigned packages.

The SMB client is statically linked under LGPL 2.1 or later. See
`S60v3/deps/libsmb2/COPYING` and `LICENCE-LGPL-2.1.txt`. The 7-Zip C sources
carry their own notices and `S60v3/deps/7zip/DOC/License.txt`. Include the
corresponding sources, notices and relinking instructions with distributions.

### Checking the SMB and 7z round trip

Use a disposable guest drive and a writable test share. The host needs Python
3 and `7zz`. Here `E_ROOT` and `D_ROOT` are the desktop emulator's host
directories for the guest drives. `SHARE` is the host directory exported by
your SMB server.

1. Run `python3 S60v3/tests/roundtrip.py prepare E_ROOT SHARE`.
2. In XP Files, mount the share and copy `E:\Roundtrip\upload.bin` to its root.
   Use **Copy to 7z** on the local `Roundtrip` directory and save
   `Roundtrip.7z` at the share root.
3. Open the share's `solid.7z` and extract the archive root to D:.
4. Run `python3 S60v3/tests/roundtrip.py verify E_ROOT SHARE D_ROOT`. It checks
   the upload, the extracted directory tree and the archive generated by
   XP Files, including the Unicode path, empty file and empty directory.

## Symbian^3 and Belle

The project in `Belle` builds the same application, with the SMB and 7z support
described above, for Symbian^3, Anna and Belle phones.

- All text fields support split view input. While the on-screen keyboard is
  open, XP Files uses the part of the screen above it and keeps the edited field
  or line visible.
- The code is compiled for the ARM1176 CPU of these phones (ARMv6 with VFP).
  The options are in `Belle/sbs/arm1176.xml`, because SBS ignores `OPTION GCCE`
  in MMP files.

To build it, run `python3 S60v3/prepare.py` and copy the checkout as described
for S60 3rd Edition, to the drive of the Nokia Symbian Belle SDK. The build uses
GCCE 4.4.1. Check the paths in `Belle/build.bat`, run it, then see
`Belle\out\build.log` and `Belle\out\Xplore.sis`, which is unsigned as well.

## Series 80 v2.0: Nokia 9500 and 9300 Communicator

X-plore now also runs on Series 80 v2.0 (Symbian OS 7.0s), the platform of the
Nokia 9500 and 9300 Communicators. It has been tested on a Nokia 9500.

- Uses the whole 640 x 200 screen and the full keyboard.
- Keys: top command button = Menu (left soft key), bottom command button =
  Back (right soft key), rocker press or Enter = OK. Esc and the Menu key also
  work.
- Shows all drives, e.g. C: (Communicator memory), D: (memory card),
  E: (RAM disk) and Z: (ROM).
- Includes all 26 languages.

The Series 80 build lives in the `S80` folder. It is built on Linux with Wine and the
Nokia Series 80 DP 2.0 SDK:

    S80/scripts/build-s80-wine.sh build    # -> S80/sis/xplore.sis

Install `xplore.sis` on the Communicator. Build details are in [S80/README.md](S80/README.md).

The S60 2nd/3rd edition builds are unchanged: the Series 80 parts of the shared
code are only compiled when `S80` is defined (in `S80/xplore.mmp`).

The Series 80 port is unofficial and is not supported by Lonely Cat Games.
