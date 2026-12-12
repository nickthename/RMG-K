# Replay practice for Smash 64

Open **Replays → Practice** while no game is running. Practice works offline with recorded VS matches. Live netplay and spectator streams keep their normal controller paths.

## Start a drill

1. Select a session in Replays and click **Scan selected replay**, or use **Open replay…** to pick a `.krec` or `.rmgr` file. Scanning a session fast-forwards the emulator once and indexes all the games it finds.
2. In **Find situations**, set **Play as** to your recorded port and choose your opponent. Pick a situation, adjust the filters, then select a row. Both ports must be recorded human players for takeover.
3. Choose **Opponent defense**. Each setting starts at **Recorded**, so you can vary just the behavior you want to work on.
4. Set **Take over early** to how many frames before the selected moment you want control. **Lead-in** adds recorded frames before that handoff. With a 45-frame lead-in and takeover 18 frames early, each attempt starts 63 frames before the event. The lead-in is shortened near the beginning of a game.
5. Click **Start practice**. Once the emulator reaches the checkpoint, controller 1 drives your chosen fighter after the lead-in. Other ports keep playing the recording. The loop runs for the specified number of seconds after the event, assuming 60 frames per second.
6. Press **D-pad down** on controller 1 or click **Retry** to start the loop over. Holding the button counts once. Click **Stop** to change the defense or pick another result.

**Save task…** stores the search, selected situation, timing, defense and original file paths in `practice-tasks.json` in the RMG-K user data directory. Pick the task and click **Load task** to return to it. Keep the source recordings at their original paths. A later session rescans the recording to reconstruct the checkpoint. Deleting a task leaves the recordings alone.

## Searches to try

| Goal | Find situations | Opponent defense |
| --- | --- | --- |
| Work on finishing a stock | Hit landed · choose any move · They survived · 180 frames | Smash DI away, then Jump |
| Vary a missed chase | They teched · Tech right | Set Tech 1 to Random and enable rerolls |
| Improve shield pressure | Hit their shield · Forward air | Keep the recorded response or take over earlier to change your spacing |
| Practice escaping a sequence | Hit taken · choose the opponent's move | Leave them on Recorded and control your own escape |
| Revisit a moment by hand | Specific match frame · enter its frame number | Choose any settings |

You can also search move starts, grabs, missed techs, ledge grabs, landings, combo ends and stock losses. **Custom action ID** accepts hexadecimal action IDs, useful for character-specific moves. Frame numbers are relative to each game. Filters for damage and hit count refer to the other fighter. At a combo end the hit count comes from the frame before the counter cleared.

**They survived** means the opponent kept their stock through the entire chosen window. **KO +42f** means a stock loss or death animation was observed 42 frames after the event. A recording that ends early without a KO is **Incomplete**. **First response** reports the first observed tech or missed tech in the window. These filters describe what happened, without deciding whether a follow-up was guaranteed. The format lacks an attacker ID, so hit searches infer contact from damage and the attack animation. Projectiles, items, trades and extra players can produce missed or misattributed hits.

## Defense settings

- **DI** can preserve recorded inputs, center the stick, use smash or slide DI, or randomize between those two. Pick the direction and strength, and set the first hit where DI should begin. Strength changes the interval between stick transitions during hitlag.
- **Tech 1** through **Tech 5+** specify successive landings. The last setting repeats. Left and right are stage directions. Forward and backward follow the fighter's facing. **Random** uses the four relative weights. For equal chances of each successful tech and no misses, use 1, 1, 1, 0. All zeroes produce a miss. Disable **Reroll on each retry** for a repeatable random sequence.
- **Act out of combo** attempts a jump, an aerial, a special, fast fall, shield, jab or tilt as hitstun ends. Neutral holds no inputs. Ground moves wait for a grounded opportunity and aerials require the fighter to be airborne. A custom tech takes priority during tumble.
- These LabRat-inspired options send controller inputs. A buffered button, hitlag timing or a character's action rules can change the result. Selecting a tech situation automatically allows at least 18 frames of early takeover. Increase that value if the recorded tech was already buffered or a hit happened earlier.

## Recording support

- A **.krec** works on its own for search and practice. Use the same ROM and settings that reproduce the session in normal playback. The memory reader recognizes Remix 2.0.1, US and Japanese Smash 64, and US 19XX TE 1.6 by MD5. Use the accompanying emulator core for checkpoints.
- A **.rmgr** match can be searched and bookmarked without a ROM. The importer reads the Smash 64 state stream in [RMGR v6](RMGR_SPEC.md) and also handles the v5 prototype layout used by rmgr-viewer. It skips countdown frames and ignores embedded cheats and saves.
- For takeover from an imported match, click **Pair .krec…** and choose its original session. RMGR stores fighter state and processed inputs but lacks a full emulator checkpoint. This implementation uses normal session playback to recreate that state. It requires a unique match of 12–31 consecutive samples for both fighters and verifies their positions again at the checkpoint. If pairing fails, scan the session directly.
- Scans are limited to 360,000 ongoing frames. The importer limits both file and decompressed data to 128 MiB. The checkpoint stays in memory for the active drill.

The memory readers in `Source/RMG-Core/Replay` come from hopskipnfall's [RMGR recorder PR #310](https://github.com/Jay-Day/RMG-K/pull/310) at `06fd41a9`. The defense controls draw on [LabRat](https://github.com/nickthename/smashremix/tree/labrat). Practice implements them in the emulator and does not require a LabRat ROM.

## Checks

Run `Tests/Practice/run.sh` with a C++20 compiler and zlib. Pass optional `.rmgr` paths to parse additional matches and print sample search counts.

After a Linux release build installed into `Bin/Release`, run `Tests/Practice/integration.sh`. It executes a small original counter program in the bundled core and checks two checkpoint restores. A second test runs the practice session code against a generated two-player KREC and simulated fighter memory, including input handoff, retries, a mismatched checkpoint and stream exclusion.

For a game-level check, use a known two-player recording that syncs from boot. First leave defense on Recorded and verify the lead-in and takeover with each port. Then select a tech, set Left and Right separately, and compare the landings. Repeat with randomized weights and a fixed seed. Check the first legal action and DI timing with frame advance. Finally stop practice and play the same recording normally to check that the recorded inputs are unchanged.
