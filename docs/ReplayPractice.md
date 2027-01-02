# Replay practice for Smash 64

Open **Replays**, select a KREC and click **Practice**. The first visit converts the recording. Return to the same entry to reuse the result. **Open recording…** also accepts a practice RMGR directly, including one copied from another machine. The command line equivalent is `RMG-K --practice "file.rmgr"`.

Add the matching .z64 to the ROM browser before converting or taking over. The mapped builds are Smash Remix 2.0.1, US and Japanese Smash 64, and US 19XX TE 1.6. Browsing without a ROM uses the embedded one-second previews. Full playback and exact frame stepping use the matching ROM. Conversion depends on the original recording playing in sync.

Practice opens in the main RMG-K window. **Replays** goes back to your recordings. **Saved situations** opens your practice library from either window.

You can scrub, play, filter moments and take over as soon as the first playable frames appear. The timeline grows as conversion continues. Playback waits if it reaches the newest available frame. A combo’s hit count can increase as more hits arrive. The finished file keeps your place in the viewer. Cancelling leaves the available portion open for this session only.

## Find a situation

- **Play as** starts on your local port. Click a player or drag the slider to switch sides. Stock icons follow the current game, and your selected port stays the same when characters change. In singles, the other player is automatically the opponent. With three or four ports, the first other port is used.
- The filter icon beside **Moments** opens fighter and damage ranges for both players. Ranges include both endpoints and use the percentages displayed on the event row. Filters stay applied when collapsed. Use the curved arrow to clear them.
- The upper strip shows the entire session, split by game and colored by opponent. Hover over a game for its matchup and time. The game selector lists every matchup. The lower strip zooms into the current game. Stock losses appear above it and search results below.
- Each game has one matchup header. The percentages on each event follow the same left-to-right order as the fighters. Select a moment to jump to it. Try **My combos** or **Hits landed** with a move filter. The combo list tracks the victim's in-game combo counter. Hits use damage and nearby attack animations. Treat attribution as approximate, especially with items, projectiles or more than two fighters.
- **My tech chases** jumps to the opponent's landing. **Missed tech chases** narrows that list to opportunities where they weren't hit or grabbed during recovery or in the eight frames afterward. An immediate get-up after a missed tech counts as part of recovery. Both lists let you filter by tech in place, roll direction or missed tech. Left and right follow the stage. Away and toward use your position at landing.
- Drag either strip or press Space to play or pause. Left and Right jump two seconds. Shift with Left or Right steps one frame, as do comma and period. Time and frame numbers are relative to the current game. A single step holds the last picture while the emulator prepares the requested frame. Larger jumps can show a thumbnail right away. During a seek the emulator advances through the inputs and starts drawing a few frames before the requested picture. Only sampled VS gameplay is included. The preview is silent.

## Find and practice a combo

Pause at an opening, choose **Play as** and click **Find combo**. The search uses the two players, damage, position, facing and current actions from this frame. You can still scrub the replay before running it.

- **Starting move** defaults to **Continue from here** during an attack or hitstun and **Any opener** in neutral. You can also pick a specific move. A hit already in progress counts as the opener when continuing. Only damage added after this frame counts toward the result.
- **Use multihits** limits each use of a move. **Off** allows one impact, **Short** allows three and **All** allows the full move. A second use starts a new count.
- **Target DI** can be None, Away, Toward, Left, Right, Up or Down. Away and Toward follow the fighters on each hit. Choose when DI starts, stick strength from 53 to 80 and one to twelve taps per hit or **Max taps**. The target taps during hitlag with a neutral frame between taps. A multihit counts as one move for **Start DI**. Throws count at release and do not get DI taps.
- **Route goals** lets you require a second move, a finisher or both. **Grab** accepts either throw.
- **Tech reaction** sets how long you must use the same inputs after each landing before responding to the opponent's choice. The default is 18 frames. Zero allows an immediate read. A shared jump or attack can start earlier if it works against every response. The practice search can also release the stick earlier on takeoff and delay a directional aerial to avoid an instant reversal. It checks the new timing against all four options.

Click **Find combos**. The viewer selects the best result as the search runs. Once you pick a route, play it, step through it or open **Inputs**, the selection stays put. **Stop** keeps the results already found. Click a row to play it in the replay viewer, use the speed control to slow down, or step through individual frames. Frame 0 is the original replay cursor. A green dot marks each hit. **Inputs** highlights the current button and stick combination as the route plays and shows frame ranges for holds. Click an input to see that frame with both controllers displayed.

Use **Difficulty** above the results to filter instantly, even during a search. Try **Up to Medium** for practice or **Up to Hard** to include demanding links. **Easy only** and **TAS only** isolate the ends of the scale. **All levels** is the default. You see one version of each direct move sequence at a time. A single chase and a longer chain can appear separately under the same opener. When two recordings of the same moves both KO and get back safely, the list favors the easier one. **TAS only** can reveal the original high-precision recording. Hover over a result for the reasons and example frames.

Results are grouped by where the opponent ends up. Damage is still shown for reference.

1. **KO** in amber means the opponent lost a stock before they could escape. The finder favors a safe return, then easier and quicker finishes. Winning the match while still airborne counts as safe. Click **KO** under **Jump to hit** to see it.
2. **Likely KO** means the opponent could act but lost the stock in every recovery tested. Other recovery inputs may work.
3. **Offstage** routes favor distance to the nearest floor when the opponent can first act. A launch below the stage includes the climb back up. Hover over the result to see the distance and whether the opponent reached the stage or grabbed the ledge.
4. For onstage endings the finder favors landing closer to an edge.

Within each group the list spreads out routes that share an opening or repeat the same link. When several safe direct KOs of the same difficulty appear together, the list shows different setups sooner, even if they take longer. Different setups can still use the same finisher, such as Up air → Up B.

If two direct combos of three or more moves differ only in the last move, the list hides a weaker non-KO ending when a safe, equally easy or easier finish is available. It keeps alternate kills, easier endings and the lesson you’re watching. Changing **Difficulty** compares the eligible recordings again.

**Return unconfirmed** refers to your own recovery. The finder couldn’t show a safe landing after a KO, or you lost your stock while it tested the opponent’s return. Those routes go to the bottom of the list. If the only KOs in your difficulty filter have unconfirmed returns, those KOs stay at the top.

**Tech chase** rows appear in the same list. Select **In place**, **Roll left**, **Roll right** or **Missed tech** to watch the response. A response marked **→ Tech chase ›** opens another four choices. Use the button with the previous roll’s name to go back. For example, if only one of the four choices leads to another chase there are seven playable paths. **3/7 KO** counts the paths that actually KO. It doesn’t estimate your chance of getting a KO. The row shows the hardest path’s difficulty. A row needs a KO on every path to qualify for the KO exception above.

Each highlighted interval marks a shared approach. The **Coverage** or **Chase** heading shows the first frame when the attacker changes inputs depending on the tech. That can be later than the reaction setting. **If they land** means the opponent can act just before touching down, so a jump could avoid the chase. Every chase assumes the opponent lands.

**Debug export…** saves a single playable KREC. Select a combo or tech response and pause at the frame you want to discuss. Send that file to reproduce the situation. It plays the selected inputs from your search frame. You can also export while the search runs or when no results match. The file includes the controller history needed to reach the position, game settings and any starting save data, plus the build, ROM digest, game and frame, search options, difficulty filter, visible list, selected path, ratings, hit timings and controller tracks for all its branches. It omits replay chat, player names, local paths, the ROM and emulator snapshots. Saving is local and does not send the file anywhere.

Choose **Practice combo** to take over at frame 0 after up to 45 frames of lead-in. Use physical controller 1 even when playing as P2. Check your controller mapping if a D-pad shortcut is missing.

| Control | During combo practice |
| --- | --- |
| D-pad right | Watch the selected route from the start, then return to a fresh attempt |
| D-pad up | Watch the next visible combo or tech response, wrapping at the end |
| D-pad down | Cycle demo speed through 1×, 0.5× and 0.25×. Live attempts run at normal speed |
| D-pad left | Retry immediately, including during a demo |
| Start | Open the same practice settings as a normal takeover |
| Escape | Return to the viewer with the current combo and branch selected |

On the **Combo** row, use left and right to browse the filtered results. Each complete path through the tech choices is a separate demonstration. Press **A** to watch or **Start** to practice the selected route. Changing combos keeps your settings. Automatic retries wait at least until the end of the selected route.

**As found** uses the search’s DI and the selected sequence of tech responses. Change either setting independently, including during an attempt. If your timing changes, the partner responds to actual hits and landings. **Recorded** uses the original replay. **Watch** always shows the inputs verified by the finder, even if you’ve changed the partner settings. Only Watch shows the controller inputs and demo speed.

To try the US example, open `Examples/us-tech-right.krec`, select P1 and pause on frame 30. Try **Neutral air** with **Forward throw** second and **Forward air** as the finisher. Look for at least 42% damage. The solver can insert other moves before the finisher. Clear the goals and try **Any opener** to compare other routes.

### How difficulty is estimated

The estimate assumes a conventional analog stick. **Easy** means few detected demands. **Medium** includes practiced inputs such as a double-jump cancel with some timing room. **Hard** can include one exact link, a quick cancel, a fast change between sustained holds or a one-frame release and return to full drift. **TAS** flags tool-assisted precision, such as crossing the stick in one frame exactly on a button press, snapping back immediately, several exact links, repeated instant cancels or a very early tech read. Several smaller demands can also add up.

Each rating describes a particular recording. The same sequence of moves can have an easier execution. The solver checks the attacker's actual stick path, button presses and in-game actions. Holding down from a fast fall into down air is easier than reversing straight into up air. Pressing A then R can use different fingers. Repeatedly pressing the same button earns a penalty. The opponent's DI and extra hits from a single attack do not count as extra commands.

The solver tries to simplify the stick movement between hits for every fighter. It can keep holding through a short correction, coast instead of braking, widen a brief release around a button press, or start a turn earlier or later. It tries these changes on either axis, on the ground and in the air. During a tech chase it preserves the shared approach and reaction window. Each proposal must reproduce the moves in the emulator and preserve the finish, return safety and difficulty or improve them.

A turn between two sustained holds is different from needing to press a button at the exact moment you cross the stick. The check looks for firm deflections on both sides of the same axis. A small overshoot on the way back to center or a change of sign while rounding a corner alone does not trigger the reversal penalty.

For follow-ups the emulator shifts a jump, attack or stick change and the inputs that follow it by one or two frames. For partial horizontal holds it also tries a stronger and weaker stick position, eight units each way on an 80-unit radius. It checks whether the same move still connects before the opponent can escape. Only the tightest check per move counts. These tests measure local tolerance. The later combo might still change, and the rating cannot predict an individual player's success rate.

### How the search works

Two local emulator workers restore the same frame and check both fighters. One pursues the strongest routes. The other has its own budget to try simpler approaches, leave time to move the stick and favor more forgiving follow-ups.

A one-frame change can put you on a different part of a platform. To explore more openings, the search normally groups nearby positions together. If the unrestricted search runs out of candidates before finding a safe KO, it uses its remaining budget to try up to one more timing at each step.

The first worker also retries demanding direct combos, starting with KOs. For a difficult offstage finish it can try the same last attack after a different launch. A small change in the previous hit can give you more time to jump or turn. The finder tries its most forgiving adjustment on each candidate before refining any one of them.

It can start a double jump earlier, skip it and attack on the way down, or replace a hard countersteer with a release or delayed drift. It can also give the stick time to turn and retime a landing cancel after contact. The emulator checks the new inputs against the same moves and DI settings. Hit timings can change. A confirmed safe KO has to stay a safe KO. The solver can still miss easier versions, especially for tech chases.

The practical search can also revisit a KO that needs a fast stick turn. Releasing the stick before an attack may leave you short of the next hit. If the route resumes the same drift, the finder tries holding it longer before the next jump or attack. It keeps the change only if the full combo still works and the controls get easier.

Both workers run together so changing difficulty does not restart the search. If they find the same sequence with the same outcome and difficulty rating, the list favors the recording with fewer timing and stick demands, then the faster finish. An exact tie goes to the practical worker. The demo you are watching stays selected until you move on.

The two counters sum work across both passes. Hover over them to see the additional timing and stick checks.

- **Screened** counts attack timings considered along projected approaches, jumps and drifts. The solver uses Launch Lab’s US move measurements, the players’ motion, the stage floors and the opponent’s path in the game to prioritize likely contacts.
- **In-game** counts controller sequences tried from the selected frame or a later point in a route. Each attempt runs the ROM to check contact, damage, recovery and any opportunity to escape or tech. A single trial can span dozens of frames. Neither counter converts directly to the trial count in Launch Lab.

When extending a route, the search balances the opponent’s projected launch with time and reach for another hit. It reserves trials for finishers that send the opponent outward even when there’s little time for another attack. In an open search the practical worker remembers which first moves and follow-ups it has already tried at each combo length. The other worker concentrates on finding a safe KO first, then looks for other ways to start one. If only one setup looks promising, both workers can keep refining it.

The solver uses startup time and a rough estimate of reach to limit guesses at specials for the original cast. To explore a specific special in more detail, select it as the second move or finisher. This keeps extra timings and steering options available for that move.

The practical worker compares inputs after adding stick releases so it can skip duplicate attempts. The solver can reuse an earlier checkpoint when testing an input edit if both controller tracks match up to that point. If the fixed stick inputs already require TAS precision, the unrestricted search can skip extra timing probes. It evaluates each edited recording independently.

When a hit forces a landing, the search reserves time for each response, tries links after the punish and can repeat the process after later hits. It only lists a chase when every choice has a verified punish, including any required second move and finisher. The weakest outcome sets the placement. Ties give each choice equal weight at its own landing, so adding a second chase on one roll doesn’t make that roll count four times as much.

For a second jab the finder can release and press A during the first punch’s hitlag. The two workers try different approaches. The practical worker can build up to a fast walk before tilting, release the stick before forward smash, or roll the stick up during a dash and cancel the jump into up smash. The unrestricted worker can still try short stops and slides.

For grounded follow-ups the finder compares when you can act after a normal fall and after a fast fall. Reaching the platform earlier can still cost time because a heavy landing takes four extra frames. The finder checks the aerial’s current landing lag and any recent Z press. It can also test skipping the cancel when the landing itself can hit.

Some aerials get weaker while the hitbox is still active. Starting the attack earlier can keep the opponent close enough for another hit. For example, Yoshi can full hop, catch a falling opponent with weak neutral air, land on a platform and jump again for forward air. The finder tries to leave room to drift before the attack and follow the opponent after contact. This is one hit, so it works with **Use multihits** set to **Off**.

The finder checks standing and dash grabs against low airborne opponents, including after an earlier throw. Once the grab connects, it can try both throw directions from that same catch. For aerials with separated hits, it tries aiming the first swing as well as the stronger hit. It can land between swings for a grounded follow-up or drift with the opponent to catch the later hit. It also tries delaying a spike until the opponent clears the ledge. For Falcon Dive both workers check the moving grab from the ground and the air. The practical worker also tries jumping first to reach a high launch. This leaves the unrestricted worker free to keep juggling. Asking for Up B as a goal enables the rising grab in both searches. The opponent must stay vulnerable until the catch. The release can happen later.

Before listing a route, the solver replays both input tracks from the original checkpoint. The preview and practice demo use those same inputs. Results and temporary checkpoints stay in memory and leave the recording unchanged.

For offstage launches the finder can fork from the opponent’s first escape and try different jump timings, drift and recovery specials in the emulator. It never counts a stock lost after that escape as a confirmed KO. A timeout, an interrupted test or an unsupported recovery can leave the outcome open. The tests have their own limited budget and don’t change the demonstration.

The search considers up to nine connected moves within a fixed emulation budget. It can miss routes, particularly unusual specials, projectile setups and moves unique to Remix. The target takes no new defensive action before the first hit. The search tests the selected DI and stops at an escape window. Later chases share a limited budget, so a short ending can still have an undiscovered follow-up. It does not guarantee the opener or cover other DI choices. **Opener only** means no linked follow-up was found. In games with more than two ports, the other ports keep their recorded inputs.

## Saved situations

Choose a player and **Start control** timing, then click **Save situation** and name the drill. Open **Saved situations** from Replays or the viewer to search by name or fighter, rename, remove, or practice a drill. D-pad right cycles through the visible list in order, wrapping at the end. Your current defense, music and loop settings carry over. **Back to replay** returns to the moment you were reviewing.

Each file in `Data/Practice/Situations` contains a preview, the selected player and opponent, the lead-in and takeover frames, a ROM digest and the full compressed original KREC. That includes any embedded chat, player names and save data. The drill works without the source files. Keep the matching ROM in your ROM library. Local seek caches still speed up loading.

## Take over

Set **Start control** to the cursor or a few frames earlier, then click **Take over**. Up to 45 frames of recorded play lead into each attempt. Physical controller 1 takes over your chosen port. Both selected slots must be human. The opponent follows the original inputs by default.

In both types of practice the small VS combo counter appears above the opponent’s percent starting with the second hit. Remix draws its own counter if enabled. Otherwise the emulator reads the artwork from the local Remix ROM or uses a text counter when unavailable. The controls are in the Start menu.

The match clock is hidden and cannot time you out during practice. The separate loop timer defaults to four seconds after handoff. If you’re still landing hits when it runs out, practice waits until the opponent has been clear of hitlag, hitstun, grabs and throws for half a second. Each new hit restarts that grace period. After a KO, you get at least one second from the start of the opponent’s KO animation before the loop restarts. Press **D-pad left** to retry sooner.

| Controller 1 | Action |
| --- | --- |
| Start | Pause and open practice settings |
| D-pad or stick | Move up or down and change values left or right |
| A | Open all choices for a setting, confirm the highlighted choice, or select Return to viewer |
| B | Back out of the choices without changing the value, or resume from the main settings list |
| Start while paused | Resume with confirmed changes |
| D-pad left outside menu | Retry immediately |
| D-pad right in saved situations | Next saved situation in the current list |

In the options grid, the dot marks your current choice. Use the stick or D-pad to move the highlight. Hold a direction to scroll.

Music starts off in practice. Turn **Music** on to hear the soundtrack. Sound effects keep their normal volume.

Turn **Opponent playback** off to stop replaying ordinary movement and attacks at handoff. The recorded lead-in still plays, and existing actions and momentum can finish. DI and tech settings still work. Recorded DI and tech inputs follow the original timing, so changing the timing of a hit can change the result. Use **Loop length → Manual** to practice until you retry.

**Act out** works with playback on or off. With playback off, leave it on **Neutral** for a stationary partner or choose a response such as **Up B**. The opponent tries that move as soon as hitstun ends, then returns to neutral input. With playback on, **Recorded** follows the original inputs. The game determines whether a move can come out.

**DI strength** offers Recorded, None, Low, Medium, High, Max and Random. Low uses the old slow Smash pattern. Max attempts a fresh tap every hitlag frame. Recorded and None disable Direction and DI starts on hit. The cursor skips grayed-out rows. Random techs, DI and DI direction roll again on each retry.

Select **Return to viewer** or **Return to library** in the menu, or press Escape to go back. The emulator draws this menu over the game. No patched ROM is needed.

## Files and tradeoffs

The prototype writes a private multi-game RMGR revision to `Data/Practice` in a portable install. It has no dependency on a separate KREC after conversion. It is incompatible with the existing RMGR web viewer and single-game drafts. A recording includes the original input stream and setup data, including any embedded chat, player names and save data. Consider those contents before sharing.

The compact revision starts with the bytes `52 4D 47 52 81 4C 41 42`. The eight-byte signature precedes a 16-byte ROM MD5, a 32-bit compressed length, the qCompress-encoded original recording, 192×144 JPEG thumbnails, a qCompress-encoded frame index, its 32-bit compressed length and a 32-bit frame count. Numeric fields use little endian except the standard qCompress wrapper. Each 172-byte index entry contains a 64-bit thumbnail offset, input cursor, game number, game frame, stage and four fighter samples. Frames within the same second share an offset. After the entries comes a 32-bit icon count, then a 32-bit game/port key and 80 RGBA5551 pixels per stock icon. The viewer can also read the earlier 0x80 practice revision with its full frame sequence.

For compact recordings the local emulator renders 1280×960 frames around the playhead. The viewer receives raw RGB pixels through shared memory. Enlarging the window reveals the additional detail without re-converting the file. The **Preview** badge marks the 192×144 thumbnails used during seeks or when the matching ROM is unavailable. The 28-frame memory cache and three transfer buffers hold about 109 MiB of pixels combined. No movie is written. During conversion the worker also writes disposable checkpoints to `Cache/Practice`, about ten seconds apart. The first is a full snapshot for each game. Later ones store changed pages relative to that game’s first snapshot. These never travel in the recording. Without them, a long seek may require simulation from the beginning. Practice verifies the recorded positions before takeover and uses a separate memory snapshot for retries. The controller hooks only run during offline file playback.

A local comparison on a 27,682-frame, two-game Remix recording reduced file size from 493.8 MiB to 3.56 MiB and conversion time from 40.5 to 17.0 seconds. The separate seek cache was 16.0 MiB. All indexed game fields matched across both conversions. Actual size and speed depend on the match and machine.

The memory readers come from [RMGR recorder PR #310](https://github.com/Jay-Day/RMG-K/pull/310) at `06fd41a9`. The defense options draw on [LabRat](https://github.com/nickthename/smashremix/tree/labrat).

## Checks

Run `Tests/Practice/run.sh` for search, controller planning, execution ratings, legacy RMGR parsing and defense. After a Linux release build, `Tests/Practice/integration.sh` checks rollback, stock icon decoding, the VS counter, defense settings, demo playback, switching routes and retries with a simulated match.

For a full check, run `python3 Tests/Practice/combos.py --us "/path/to/US.z64" --remix "/path/to/Remix.z64"` with a working OpenGL display. The Remix argument is optional. The test uses the example recordings and generates controller inputs for Dream Land, including Yoshi’s up tilt against Falcon at 0% near the side platform. It checks varied follow-ups from that opener and from an attack already in progress. Recovery checks include a low spike where Falcon can grab the ledge with an early up-B and a long launch where Link can land by delaying up-B. The test also plays selected routes and tech branches through the regular replay renderer to check offstage positions, damage, KOs and landings. No ROM is included.

To check the side-platform Yoshi ditto with a local copy of the recording, run `python3 Tests/Practice/combos.py --remix "/path/to/Remix.z64" --yoshi-ditto "/path/to/replay.krec"`. This check uses game 1, frame 1882. It looks for a safe **Up tilt → Neutral air → Forward air** KO and two different ways to perform **Up tilt → Up air → Up air → Back air → Forward air**. It replays a five-hit version rated Medium or easier through the renderer to check the hits, KO and return. The replay stays local.

For the Yoshi versus Falcon recording, use `python3 Tests/Practice/combos.py --remix "/path/to/Remix.z64" --platform-chase "/path/to/replay.rmgr"`. This tests Fair as the second move around game 1 frame 2298 with zero and 18 frames of reaction. It renders the full set of paths at each delay, including the practice search at 18 frames. It also checks a buffered second jab in game 1 with multihits off. In game 2 it checks the falling neutral air variant at frame 668 with multihits set to Short and Off.

For the two local Falcon debug exports, run `python3 Tests/Practice/combos.py --remix "/path/to/Remix.z64" --falcon combo-g1-f4103.krec combo-g1-f4535.krec`. Either file can also be checked alone. The first tests both throw directions, a light landing and a last-stock Falcon Dive with and without a finisher goal. The second checks three up airs into down air, plus both hits of forward air into down air with and without an intervening up air. The test replays the resulting controllers through the graphics plugin.

For the Yoshi versus Jigglypuff debug export, run `python3 Tests/Practice/combos.py --remix "/path/to/Remix.z64" --late-aerial combo-g1-f7030.krec`. This checks that a default search keeps the drill KOs and finds a returning **Forward air → weak neutral air → Forward air** KO rated Medium or easier. It replays the inputs through the renderer to check the jump, the 11% hit, the platform landing and the finish.

For the Yoshi versus Ness recording at game 1 frame 888, run `python3 Tests/Practice/combos.py --remix "/path/to/Remix.z64" --nearby-timing "/path/to/replay.krec"`. This checks that the search finds two safe KOs after Up tilt → Up air → Neutral air and plays both through the renderer. One continues with another neutral air and the other with down air.

Run `python3 Tests/Practice/combo_debug.py "/path/to/export.krec"` to read a debug export. Add `--json` to see the complete report. With `--rom "/path/to/game.z64"` and a working OpenGL display, the script plays the recording through the renderer, checks the selected path and runs both searches from the saved position. A different build can produce different results.

To compare execution with human play, run `python3 Tests/Practice/controller_samples.py match1.rmgr match2.rmgr` on local two-player Replay Practice recordings. For KRECs, add `--rom "/path/to/game.z64"` and use a working display for conversion. The script prefers an existing archive, checks its embedded recording for duplicates, and skips Combo Finder debug exports and recordings with no detected VS match. It reports aggregate counts locally.

The script checks each player separately in each game, ignoring menus. To include a player's inputs in any statistic, including jump timing, it requires at least 12 different intermediate stick strengths across the two axes during play (absolute values 8–71). This filters out fixed-direction controls. The recording cannot identify the hardware, and a short game may have too little stick activity to qualify.

The main report looks for strings of damage events counted together by the game. It counts distinct normal attack and grab starts between contacts to separate follow-ups from extra hits of a single move. These are observations from matches. The meter alone cannot establish that the opponent had no escape.

- **Stick travel** measures polls between firm holds on opposite sides of an axis (at least 55 units each way). A release measures intervening polls before the same hold returns after passing close to center. Both use a 12-poll window.
- **Button timing** compares consecutive press events up to 12 polls apart, separating repeated buttons from different buttons. A held button adds no presses. Simultaneous buttons form one event.
- **Jump timing** counts double-jump animation frames before a follow-up attack. The last bucket includes intervals of 12 frames or more.

Pass `--check-ratings` to compile the production input checks with a local C++20 compiler and count how many recorded strings they flag as TAS. This checks the stick and button sequence from the first contact to the last. The complete solver also tests move timings and game states in the emulator.

Pass `--aerials` for individual aerials, including attacks outside combos. The report pairs each new aerial animation with the preceding controller poll. Damage during the animation can include items or projectiles. It also measures same-direction releases around neutral air and double-jump timing for Yoshi.

These samples guide which inputs to try. A small set of matches cannot establish a physical limit.
