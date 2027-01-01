# Changelog

## OEPL2

### 0249
- **Battery type** (OEPL2_Protocol spec/06, command BATTERY 20): a tag can be told it runs on NiMH cells. It keeps
  that in its settings (through an unpair and a new pairing too) and reports it in identify TLV 19, with its limits
  per type. For NiMH the low-battery icon comes on below 2350 mV at rest instead of 2450 mV; no updates (2200 mV) and
  switching off (2000 mV, 1.0 V a cell) with the radio on stay. Storage mode sets it back to primary cells. The type
  sits in a byte of the settings record that older firmware keeps as it is, so going back to 0246 and forward again
  keeps it. A coordinator 2.9.0 or later offers it (expert settings)
- **What pictures cost** (identify TLV 1A): 0.75 mC per KB on air and 0.13 mC for the rest of a picture, and the
  refresh (57.7 mC) on the 2.2" black/white/red it was measured on (POWER.md), for the coordinator's battery-life
  estimate. Other displays' refresh is not measured yet, so it is left out for them
- The identify packet has room for 240 bytes (200 before: with a long name, NFC and a label the new TLVs did not fit)
- (0247 was a new test build; 0248 was skipped)

### 0246
- **Fixed: a hang right after a bootloader update** until the watchdog restarted the tag (about 30 s): the firmware
  took its interrupts from whatever page 0 held, and after the update that is the new bootloader. It now sets its own
  vector table at start. Found with a power-cut test of the bootloader update
- **A bootloader update cut short by a power loss** (the tag runs on the stub page) is now reported as such
  (identify TLV 13 state 3, "update unfinished"), and firmware updates are refused in that state: there is no
  bootloader to install them, and the received firmware stayed staged until a bootloader was back, which then
  installed it unasked. Another BOOT_UPDATE finishes the update
- Tags set up by hand (the display block) get the pairing and status layout of the biggest stock size their picture
  holds, instead of always the smallest
- (0247 and 0248 were test builds)

### 0245
- **Fixed: the tag's name was kept in the record of image slot 1** (0243): a tag read that slot's bytes as its name,
  and setting or clearing a name overwrote or deleted the slot's record. A tag whose current picture was in that slot
  showed no picture after its next restart until the coordinator sent it again; nothing else was affected. The name
  now has its own key, and a leftover record that isn't a slot is removed at start. Update every tag on 0243 (a
  coordinator 2.5.1 or later sends no names to 0241-0244)
- Setup mode: the measuring steps PROBE, BLINK and WATCH_PINS for the coming setup wizard (OEPL2_Protocol spec/14)
- (0244 was a test build)

### 0243
- **The tag's own name** (OEPL2_Protocol spec/06: command 18 NAME, identify TLV 16, feature bit 13): up to 20
  plain characters, kept on the tag, shown on the "AP Found" and diagnostics screens. A coordinator (2.5.0 and later)
  sends its name for the tag and takes the tag's when it has none. Kept when the tag is unpaired, cleared by storage
  mode, never sent unencrypted (not in the JOIN_REQ, not in setup mode)
- Shared_Tag_CPP_Libraries b245524 (built-in compressed images with two streams; not used by this firmware's screens)
- (0241 and 0242 were test builds)

### 0240
- **Setup mode** (OEPL2_Protocol spec/14, draft): a tag whose infopage was erased, or of a type this firmware doesn't
  know, starts in setup mode and pairs with the coordinator's setup wizard. The wizard writes a working infopage: a
  known type's template, or for a new type a *display block* (driver, resolution, orientation, offsets, colours) that
  this firmware reads in place of the stock fields. Debug access is left open on newer chip revisions; the stock reset
  pin (P0.21) is set
- **Label block** (command 17 LABEL, feature bit 12): the model code printed on the label and a short type name, kept in
  the infopage (write-once), reported in identify (TLV 15) and in the JOIN_REQ while the tag looks for a coordinator
- **New: the M3 5.8" BWRY strip** (792x272, two controllers), by Dunsteer (#23). Its factory infopage isn't known yet:
  the setup wizard can describe one by hand (display block driver 9)
- **Fixed: the 4.2" EL042H3WRA** (controller byte 0x0A, 400x300 BWR) drew a corrupted picture, by olanwe (#21)
- A failed image fetch waits 10 s before the next check-in (it tried again at once, several times a second)
- Setup mode reports the infopage as it is (identify TLV 14): a factory infopage of a type this firmware doesn't know
  is kept, and the wizard adds only its own blocks
- Drawing (Shared_Tag_CPP_Libraries): a full draw list frees the item (it leaked: no memory left for an image
  transfer); items drawn across the display's lines (rotated text, sideways panels) without per-pixel address math;
  mirrored items no longer read one row or column past their bitmap (or reverse memory past it), nor lose their first
  row; a line drawn twice stays mirrored; items are clipped at the edges of the screen
- Fixed (code review): a display block's Y offset was applied twice on SSD panels (it cancelled out, and the last
  rows came from past the image); a compressed image on a BWRY panel was unpacked again for each colour of a line
- (0231 to 0239 were test builds)

### 0230
- Diagnostics screen (command 15 DIAG, feature bit 11): firmware, MAC, battery, signal both ways, AP and channel, last reset
  reason, uptime; also when a phone touches the tag three times within a minute. The picture comes back after a minute
- The long-term sleep screen (no network for too long) is drawn again every day instead of every week

### 022F
- Bootloader update on request (command 14 BOOT_UPDATE, feature bit 10, identify TLV 13): a tag moved from OEPL1 by radio
  can get the new bootloader, which checks what it copies and carries on after a power cut. The tag never does it by itself.
  It confirms the command, checks its battery, makes the first page a stub that starts the firmware directly, writes the
  other pages, then the first page last, verifies everything and reports the result in a new identify. It refuses an
  unknown bootloader. Tested once, on a 4.3" with the OEPL1 bootloader; a power cut halfway was not tried, and leaves a tag
  that only a programmer can bring back while the first page is rewritten (about 0.1 s, twice)
- No UART log in release builds: 7 KB less flash, and about 7 ms less awake time per check-in. `make LOG=1` gives a build
  with the log, for debugging

### 0228
- Storage mode (command 13 STORAGE): the tag confirms, forgets its pairing and images, refreshes the screen to white twice
  and switches itself off; only a new battery (or a reset) starts it again, unpaired, with a new pairing code
- Identify: a tag whose first identify part was lost no longer sends its identify again at every check-in

### 0226
- Buttons are debounced, and a phone held to the tag gives one wake
- After a press or a phone the tag checks in at once, and again 5 s later for the work that brings
- 11.6": the picture was upside down (on the panel of tags with a MAC that ends in BA9B)
- Icons drawn over an image (no signal, low battery) no longer stay after a restart, such as a battery change

### 0224
First published OEPL2 version.
- Pairing with a code (and QR code) on the screen, encrypted check-ins and images, several access points
- Images as raw 2-bit or zlib, updates over the air, NFC content, which button was pressed, LED patterns
- The tag reports its own power figures, so the coordinator can estimate the battery drain
- A message counter is never used twice with the same key
- After pairing, the first check-in comes before the screen refresh
- New bootloader: verifies what it copied, and tries again after a power cut

## OEPL1

The OEPL1 firmware ends at version 002D, tag `oepl1-final`.

### 0029 - Slideshows
- Fixed the slideshow mode

### 0027 - Compression
- Adds zlib compression for images, especially useful on larger tags
- Fixes a bug where are sprites/objects outside of the EPD viewport would result in an overflow
- After a button press, a second check-in is scheduled after 10 seconds, or after the 'button' preloaded image is drawn
- The tag will no longer go back to the previous image after a button press
- Fixes a bug that would invalidate an interrupted transfer
- Improved compatibility with S2/TagAP-based tags
- Added support for 5.85", 5.85"-lowtemp, 2.6" and 2.7" - Thanks VstudioLAB!
- Changes to the EPD drivers to allow for linear reading of compressed image datastreams (update your AP if your image is upside down!)
 
### 0026 - Universal FW
- Incorporates Jonas' changes for LED control
- Fixed 4.3" shutdown routine
- All M3 tags should now be able to use the same binary file
- Tag type, EPD type is determined in the 'customer' UICR data as set in factory

HOWEVER:
We haven't checked all types! I have been trying to determine how the tag finds out what kind of controller the EPD uses, and I may have gotten it all wrong! I -highly- suggest only updating tags one-at-a-time, and only if you want to try the new features.

If you want to help, dump the UICR from a tag, and let me know what type of tag is is/controller it uses.

### 0025 - LED control ##
-this firmware finally allows proper led control. This requires an AP update

### 0024 - Feature parity ##
This version more or less brings the M3 tags to the feature level of the M2 tags!
- Slideshows are now working
- Preloaded images for buttons / splashscreens are implemented
- 'Battery' and 'No-RF' overlay are now correctly placed on the screen
- UC-based 2.9" tags are now supported
- Settings now working
- Code cleanup
- FW-version is now shown in the webinterface (shown as "fw: 36")

Errata: FW still uses GPIOTE for buttons/NFC events. GPIOTE consumes quite a bit more power than should be needed. Turning it off certainly helps, and optimizes power consumption by about 50%, but buttons won't work. GPIOTE is turned off for the 4.3" tags, as they don't have any buttons
