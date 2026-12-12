# Replay practice for Smash 64

Open **Replays**, select a KREC and click **Practice**. The first visit converts the recording. Return to the same entry to reuse the result. **Open recording…** also accepts a practice RMGR directly, including one copied from another machine. The command line equivalent is `RMG-K --practice "file.rmgr"`.

Add the matching .z64 to the ROM browser before converting or taking over. The mapped builds are Smash Remix 2.0.1, US and Japanese Smash 64, and US 19XX TE 1.6. The viewer can browse converted files without a ROM. Conversion depends on the original recording playing in sync.

## Find a situation

- **You** defaults to the local port from the recording. Pick the two ports of interest. The two fighter filters apply across games, so you can isolate matches against one character.
- The upper strip shows the entire session, split by game and colored by opponent. The game selector lists every matchup. The lower strip zooms into the current game. Stock losses appear above it and search results below.
- Select a moment to jump to it. Try **My combos**, **Hits landed** with a move filter, or **Opponent missed techs**. The combo list tracks the victim's in-game combo counter. Hits use damage and nearby attack animations. Treat attribution as approximate, especially with items, projectiles or more than two fighters.
- Drag either strip, press Space to play or pause, or use Left and Right to step one frame. Time and frame numbers are relative to the current game. Only sampled VS gameplay is included. The preview is silent.

## Take over

Set **Start control** to the cursor or a few frames earlier, then click **Take over**. Up to 45 frames of recorded play lead into each attempt. Physical controller 1 takes over your chosen port. Both selected slots must be human. The other ports follow the original inputs. The default loop lasts four seconds after handoff.

| Controller 1 | Action |
| --- | --- |
| Start | Open opponent defense |
| D-pad or stick | Move up or down and change values left or right |
| A or Start | Apply and retry, or select Return to viewer |
| B | Cancel edits |
| D-pad down outside menu | Retry immediately |

The drill keeps running behind the menu. Choose tech direction, DI, response after hitstun, randomization and loop length. These are controller inputs, so timing and the game state determine whether an action succeeds. Select **Return to viewer** in the menu or press Escape to go back to the timeline. The emulator draws this menu over the game. No patched ROM is needed.

## Files and tradeoffs

The prototype writes a private multi-game RMGR revision to `Data/Practice` in a portable install. It has no dependency on a separate KREC after conversion. It is incompatible with the existing RMGR web viewer and single-game drafts. A recording includes the original input stream and setup data, including any embedded chat, player names and save data. Consider those contents before sharing.

The eight-byte signature is `RMGR 80 LAB` with 80 denoting a single hex byte. It precedes a 16-byte ROM MD5, a 32-bit compressed length, the qCompress-encoded original recording, individually seekable 320×240 JPEG frames, a qCompress-encoded frame index, its 32-bit compressed length and a 32-bit frame count. Numeric fields use little endian except the standard qCompress wrapper. Each index entry contains a 64-bit picture offset, input cursor, game number, game frame, stage and four fighter samples. See `PracticeArchive.cpp` for the field order. Files can be large. A measured 27,682-frame session used 494 MiB.

The game samples support browsing and verification. Exact continuation still requires the emulator. The conversion worker also writes disposable local checkpoints under `Cache/Practice` roughly every 30 seconds. Only this installation's cache is read for acceleration. Without it, the emulator seeks from the embedded inputs. Retry uses a separate in-memory snapshot. The game checks both fighters against the index before handing off. Practice never runs in live netplay or a spectator stream.

The memory readers come from [RMGR recorder PR #310](https://github.com/Jay-Day/RMG-K/pull/310) at `06fd41a9`. The defense options draw on [LabRat](https://github.com/nickthename/smashremix/tree/labrat).

## Checks

Run `Tests/Practice/run.sh` for search, legacy RMGR parsing and defense. After a Linux release build, `Tests/Practice/integration.sh` checks rollback and the session state machine with a simulated match. For a manual check, convert a known recording, reopen the RMGR, jump to a later game, take over each side, change defense with Start, retry, return and pick another moment.
