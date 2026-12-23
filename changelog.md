# v2.7.9
- **Let Go for You** holds on for as long as your next click could still save you, so it no longer lets go before you would have yourself. It also sees every crash in time now.

# v2.7.8
- **New setting: Let Go for You** (off by default). When you hold in wave and that would crash, the mod lets go for you on the last tick that still gets you away. It then stays let go until you press again.
- The log now says whether the mod was on.

# v2.7.7
- **Wave clicks wait less.** Long waits spoiled good clicks more often than they saved early ones. A wave input now waits at most 8 ticks, and longer only when your next click would have little room, when it takes you into a portal, or when your earlier tries say so. **Longest Wave Wait** changes those 8 ticks; set it as high as the Buffer Window for no extra limit.
- **Remember Your Clicks.** The mod remembers where you clicked in earlier tries of a level, up to the point you got past. That tells it whether a click is early or just right. It never copies a click. If you crash after going by an old click, it forgets that one. You can turn it off.
- **Spamming over spikes** (Ashley Wave Trials 2 at 0.8%): your rhythm is left alone much more often. While you spam fast, a click only waits if that makes the spam itself last longer.
- **Don't Touch**: the settings that are settled moved into their own section, closed when you open the settings.

# v2.7.6
- **Ship Straight Fly steps in on your last safe tick.** It now works out for how long it could still keep the ship level, and only takes over when that runs out. Before, it often noticed too late, mostly at the first spikes of a corridor.
- It no longer stops in the middle of a corridor because your last clicks went up or down.
- A click of yours that would crash gets held back also when a very quick next click could have saved it.
- Climbs, dives and curves you get through yourself stay untouched, and it takes less than a third of the time per tick.

# v2.7.5
- **Portals: traps and the ones you're meant to take.** v2.7.3 counted every portal with another of its kind close by as a trap, also two or three in a row that you have to go into. Now a portal out of the wave only counts as a trap if you could stay a wave and get on, and the portal leads nowhere. That also catches trap portals with other spacing.

# v2.7.4
- **Wave Spam stops when you stop.** After your last click it leaves the button where you have it whenever that takes you through an opening. Before, it could add clicks there, mostly as a mini wave.
- **Wave Spam sees dead ends.** When a corridor ends in a wall and the only way on is a gap before it, the mod no longer spams you past the gap. It takes the last way out if spamming on in your rhythm leads into the wall.

# v2.7.3
- **Fixed: portals used as traps.** Some levels put rings of green cube portals around saws that a wave has to steer between (Ashley Wave Trials 2 at 79%). The mod counted turning into a cube there as getting through, and could even move a good click into the next ring. Now such a portal counts as a crash while you're a wave.
- Fixed: one harmless difference could make the look-ahead slow for the rest of the session. It now also starts fresh in every level.

# v2.7.2
- **Fixed: sliding along blocks in wave.** The mod didn't know the invisible D blocks that let the wave slide, so it thought you'd die on every such floor and sent early clicks right away. Now they wait until you're past the spike (the one-block tunnel at 19% in Ashley Wave Trials 2). The H, J, S and gravity letter blocks are known now too.
- **Wave Spam** follows tight corridors that climb or drop, instead of giving up in them.
- **Ship Straight Fly** keeps the ship level when the click you make would crash.

# v2.7.1
- **Wave Spam and Ship Straight Fly only step in when you'd crash.** Your clicks go through as you make them for as long as anything could still save you. When waiting longer would kill you, the mod changes the button, and your next click gives it back. Climbing, diving and normal ship flying are left alone.
- Fixed: Ship Straight Fly was very laggy. Both settings now think for 0.8 ms per tick at most (it was 5 ms).
- Wave: a hold that "gets through" is now checked for 150 ticks (625 ms) instead of 78. Before, the mod could send a long diagonal hold into a spike just behind that (Ashley Wave Trials 2, 2.85%).
- Wave: when a delay gets you past one spike and straight into the next, and a few more ticks get you past both, the mod now waits for those (start of Ashley Wave Trials 2).
- Wave: a fast spam that gets through at your own rhythm stays exactly as you click it.
- **Shift Fast Spam** is now off by default. **Far Gap Distance** goes up to 150 ticks.

# v2.7.0
New section **Experimental Settings**. Debug Graph and Verbose Log are there now too.

**The mod plays for you (both off by default)**
- **Wave Spam:** once you spam in wave, the mod takes over the button for as long as you keep clicking. In a straight part it keeps your own rhythm, perfectly even. Where the way goes up and down, it follows the rhythm the level needs. It clicks earlier or later than you if it has to.
- **Ship Straight Fly:** once you tap to keep the ship level, the mod holds that height, or the closest one that gets past what's ahead.
- Stop clicking, or hold the button, and you're back in control.

**Wave**
- **Shortest Wave Click** (8 ticks, 33 ms): a way out only counts if every click and let-go in it lasts at least this long. In the other modes any click counts, unless you turn on **Shortest Click in Every Mode**.
- The Buffer Window is the only limit on how long an input can wait. The separate limits of 8, 12 and 24 ticks are gone.
- **Holding On Wins:** if you'd crash by holding on and a delay gets you clearly further, the mod delays, even if you could still save yourself with a click in time.
- **Far Gap Distance** (60 ticks): how far ahead a crash may be to delay an input by more than 4 ticks.
- **Help the First Spam Click:** where only a spam gets through, an early first click waits for the first tick a steady spam can start on.
- **Shift Fast Spam:** in a fast, tight spam most clicks may move by a few ticks if that gives more room. Turn it off to keep your rhythm.

**Other**
- **Unsure Delay** (2 ticks): when the look-ahead runs out of time, the mod can still delay an input this much if that looks clearly better.
- **Log New Cases:** the Geode log gets a short line when something comes up that the rules don't settle, and how it ended.
- Fixed: the faster look-ahead could switch itself off in wave after a harmless difference.
- Deaths are now also logged with Verbose Log on.

# v2.5.3
- The mod no longer counts on a micro click from you to realign. Wave: when it checks how much room your next click has, clicks sooner than 54 ms from now don't count (it was 25 ms). In a spam with a click every 75 ms or faster it stays 25 ms, because there the next click really is coming. In the other modes, a way out only counts if its clicks are at least 17 ms apart (it was 4 ms).
- Wave: an input that waits for a way through goes one tick past the first tick that works, if the next two are as good and the wait is short, so you don't skim the wall.
- Wave: a wait of up to 5 ticks is now also used for a smaller gain in room.

# v2.4.1
- Wave: when a crash is coming within 0.25 seconds, an input can now wait up to 12 ticks instead of 8 for a tick that gets all the way through, for example into a gravity portal.

# v2.4.0
- The look-ahead is faster, so it runs out of time less often. Most of the hidden player's ticks are now worked out by the mod itself instead of by the game's own code, which gives the same result for less work.
- The mod keeps comparing some of those ticks with the game's own. If they ever differ, that game mode goes back to the game's code until you restart.

# v2.3.5
- Fixed: a wave input that waits for the first tick past an edge now takes a later one, up to 4 ticks further, if that one gets through and the first would still crash. At a gravity portal, the mod could let go one tick before the tick that goes in.
- Wave: also when the crash is further off than 0.25 seconds, an input waits up to 4 ticks if that turns the crash into getting through.

# v2.3.4
- Fixed: near a portal or spike that's turned at an angle, the look-ahead could pick a tick that is one or two off, so the wave let go just before a gravity portal instead of going into it. The game tests turned objects against your icon's own turned hitbox, and the hidden player's never turned.

# v2.3.3
- Wave: before an input waits, the look-ahead checks 0.5 seconds ahead whether waiting leads into a dead end, for example behind a portal. If it does and your own timing can still be saved, your timing wins.
- Fixed: a click that was held to a tick where it changes nothing lost that tick if you let go while it waited, and was sent too late.

# v2.3.2
More from the separate tests, on levels made up fresh:
- An orb you only touch no longer counts as fired. In robot, the look-ahead thought a held jump would fire the orb it ran into, and judged the click wrong.
- Robot: the look-ahead tries letting go all through a jump, so it finds the lower jumps too.
- Robot and ship: letting go while a press waits no longer turns it into the shortest possible tap in the look-ahead. The release gets its own tick.
- If the look-ahead runs out of time on a click that fires an orb, it's only moved if the orb would kill you within 0.2 seconds.
- While a click waits after running out of time, the mod keeps looking at the ticks ahead instead of starting over on each one.
- Firing an orb always counts as doing something, also if your path stays the same at first (a dash along the floor).

# v2.3.1
Found by tests written separately from the mod:
- Your own orbs get their flash back when the mod checks a press on them.
- The hidden player no longer breaks breakable blocks in your level, or shows the gravity flash of blue pads.
- Orbs and pads that work more than once (Multi Activate) are now looked ahead as such.
- A portal could count twice in the look-ahead after it had tried another click. It also mixed up paths that met in one spot with a different robot jump, dash, slope or gravity flip behind them.
- After a teleport portal, everything at the exit counts on the same tick, as in the game.
- In all modes but wave, a click the look-ahead calls hopeless gets a second, closer look before the mod delays it.

# v2.3.0
- The look-ahead now goes through portals. Before, it stopped at the first one and assumed everything behind it was fine, so clicks right before a transition were judged blind. The hidden player now changes game mode, gravity, size and speed, and takes teleport portals and orbs, using the game's own code.
- It still stops at dual portals, teleports with a random target, and dash orbs that a teleport turns.

# v2.2.1
- Wave, early clicks into gaps (start of Denouement): the mod now waits for the opening ahead instead of a nearer spot that only looked safer, and it no longer skips the only tick that works because it lasts a little less than usual.
- If your last few wave inputs needed holding, the mod knows you're clicking early and looks a bit further ahead for a gap. Not in spam.

# v2.2.0
- Wave: one new rule instead of the old six. The old ones compared how long you'd last with no next click, which is always longest right before the far wall, so in roomy corridors, spam and slow curves they dragged your clicks there. Now a click or release is moved only if that makes your next click easier: when hardly any next click could save you, or when you're a few ticks early for a gap. Everything else goes through as you played it.
- Orbs: a quick tap a little before an orb now waits until you reach it, instead of being lost on the way. If you keep holding, nothing changes.
- Ship: letting go is moved only when it would kill you. The tight-gap rule moved releases by a tick or two in narrow tunnels and made them harder.
- Decisions in wave are much quicker, so there's less chance of a hitch on a click.
- Debug Graph: in wave, the white ring now shows the mod's real decision, for releases too.
- The Rhythm Veto (wave) setting is gone. The new rule covers it.
- New offline test game (`tests/`) that plays the mod's real code.

# v2.1.29
- Green orb (Nathan's v2.1.28 log: both deaths at the green orb level came from clicking early, before the orb). A held click fires the first orb it runs into (cube, ball, robot, spider). The look-ahead still judged that click "savable" by letting go before the orb and clicking it again at the perfect moment, which you don't do while buffering, so it went through and the orb fired at the wrong moment. Now a press you keep holding into an orb is judged with the orb firing where it would, and only clicks after that count. If it would kill you there, it waits for the first tick that doesn't (the same in the per-tick re-checks and on the Debug Graph). If the look-ahead runs out of time on such a press, it moves only to a tick where it gets through the whole look-ahead on its own, instead of going through at once.
- Cube-like press decisions get 8 ms instead of 5 ms (one of the two green orb deaths was a time-out).
- Debug log: "real death" is logged only when you really die (the game also calls it right after a respawn, while you can't die yet).

# v2.1.28
- Wave dead ends (Nathan, Dénouement: the first click works, but on the next ones only one timing reaches the clicks after it, while the dots said many were fine). The wave checks only looked 30 ticks past a click for "a way on", and a release that survives the next stretch can still crash 40 ticks later at the gap after it. New search: for every tick in the window at once, is there any way of clicking after it that stays alive for 0.4 s past the window? Paths that end in the same spot merge, and when there are too many, the answer is "can't tell", never "dead".
  - Decisions: if your wave press or release leads into a dead end like that and a tick a little later still has a way through, the input waits for the first such tick. If nothing in the window has a way through, the usual rules decide.
  - Debug Graph (wave): orange now means "there is a way on for 0.4 s past the window", red means none (proven), grey can't tell. Updated about every 6 frames.
- Green orb: the debug log now says, for every press made on an orb, which orb, what a held click and a tap from there do on their own, and where you were, so the next log shows what happens there.
- Debug log: "real death" lines are written once per death (the game repeats the call while you're dead, which used up the log budget on one spike) and say where and in which mode; up to 600 detailed input lines per session.

# v2.1.27
- Big look-ahead bug fixed (found from Nathan's v2.1.26 wave test 1 log). The look-ahead remembers states it has already worked out, so it doesn't repeat itself. It recognized a state by m_position, which the game only updates once per frame, so in the hidden player it never changed. Every path moving at the same speed on the same tick counted as the same state, and the first path's crash was copied onto the others. In wave test 1 the right tick (pressing at about x=250 to 253 on the floor) was only really checked when it happened to be the first one tried after your own timing's crash, so it worked "sometimes". The same mix-up affected the Debug Graph colors (green on ticks that kill you), orb chains, and the exact wave search. States are now told apart by the real position.
- The hidden player's clock now runs at the real speed (seconds, not 60x too fast), and it also copies the game-mode-change time, moving-ground timers, slide and platformer fields.

# v2.1.26
- Hidden look-ahead player fixed at the root (found in the game's code): every tick the game wipes each player's per-tick collision memory and forgets orbs not touched lately, before moving it. The hidden player never did, so once it had touched a block from above and below it counted every tick after as a squeeze, and orbs it had passed stayed "in reach" forever. In the v2.1.25 log 80 of 200 checked inputs had the hidden player crash on the very first tick while you lived; every rule (wave test 1, orbs, cube jumps) was judging from that.
- The hidden player now also copies, and keeps across its snapshots, what checkpoints leave out: dash state (it could never stop or start a dash correctly), slopes, timers (block-hit forgiveness after a gravity flip), the game's per-tick state counters, rotation, and the full press state. A held button is copied as it is instead of being pressed again (which could fire an orb or jump you never did).
- Green orb (or any orb): a buffered click that would kill you is now held to the first tick you can be saved from, instead of going through.
- Dash orb: letting go of a dash while that drops you into a crash now waits for the first tick in the Buffer Window where letting go lets you live. If no tick works, your release goes through as you made it.
- Orb into orb: the look-ahead tries far more press timings per orb (12 instead of 5, up to 24 in all), so it finds whether the next orb is still makeable.
- Debug log: the stats line counts "hidden crashes you lived through" (should now be near 0); the summary counts held dash releases; the old re-press start is kept only as a comparison in the stats line.

# v2.1.25
- Wave test 1 (Nathan: the white ring was on the right tick but the click still went through at once). Cause found in his log: the wave look-ahead had an 8 ms budget and spent much of it on a "can you be saved now" search that the one-go rule doesn't need, so the scan for the right tick often stopped before reaching it, silently. Now that search is skipped for wave, the budget is 20 ms, and the log says when the scan ran out of time and how far it got.
- Cube-like press on a jump orb (Nathan: it held his click until he hit a spike): a click made while touching an orb is no longer moved to a later tick unless one click from that tick on is proven to get through the whole look-ahead, and it is never held back just because the look-ahead ran out of time.

# v2.1.24
- Log only: when no wave tick qualifies, the note now names the object (or wall) the hidden player crashes into, and where. Nathan's v2.1.23 wave test 1 log showed nearly every death came right after a click whose hold crashes about 43-48 ticks later with no better tick; this shows what it crashes into.

# v2.1.23
- Wave test 1 (Nathan: clicking all through the window mostly died, sometimes lived). His log showed the v2.1.21 rule only held a click when one input survives the whole 0.6 s look-ahead; at the end of the corridor, holding on crashes anyway, so for most clicks no tick qualified and the click went through as pressed. Now it also takes the tick where one held input lasts longest, if that is at least 36 ticks and at least 16 more than your own timing (spam sections never have a single hold that long, so they're left alone). It also now looks at early clicks whose crash is more than 48 ticks away, as long as the stretch is tight (the exact search finds only a few ways through). The debug log says why when no tick qualifies.

# v2.1.22
- Debug Graph rebuilt so every color is a simulated fact with one plain meaning (Nathan: the old colors were mostly wrong and he couldn't tell how they were calculated). Each dot is "if you click on this tick":
  - **green**: hold from there on, with no more clicks, and you live through the whole look-ahead;
  - **orange**: you live only if you also click again later (in wave this is checked exactly, every timing; in other modes by the usual search);
  - **red**: dead whatever you do (exact in wave);
  - **yellow**: the click changes nothing at all;
  - **grey**: couldn't tell in time; it keeps retrying;
  - **white ring**: the tick the mod would send a click you make right now (cube-like modes and wave presses).
  A legend is printed on screen above the "why" line. The old blue (tight-gap) and "pointless click" colors are gone: they described rules the wave no longer uses.

# v2.1.21
- Wave: "click early, hold all the way, survive" (Nathan's "wave test 1" goal). When your press or release would crash within 48 ticks if you just keep holding or letting go, the mod looks through the Buffer Window for the first tick where that one input, with nothing after it, gets through the whole 0.6 s look-ahead, and your input waits for that tick. It's proven by simulating holding all the way, so it may use the whole window (not just 12 ticks). If no tick in the window works, the v2.1.20 room-counting rule decides, as before. A press that already gets through goes as you pressed it.

# v2.1.20
- Wave: one rule instead of five (Nathan: "still feels kind of bad"). His Dec 15 v2.1.19 log showed the wave rules almost never acted: 87 times the crash was "too far", 54 times the exact search showed the older quick search had been wrong, only 8 holds. Nobody can use "you can still be saved by perfect later inputs" in a frame-perfect corridor, because it is nearly always true. The new rule counts how much room each timing leaves you: for every tick in the window (up to 12), how many different spots you can still be alive in 24 ticks later (any holds and releases). A frame-perfect corridor has one or two, a wider one many. If a later tick in the window clearly leaves more room than your own timing (at least 2 more and 1.5 times as much, or you'd have none), your input waits for the earliest such tick. In open space there are too many paths to count and the mod stays out of it; so does anything it can't work out in time.
- Wave look-ahead time limit raised to 8 ms soft / 13 ms hard, since tight corridors are where this search is cheap and where it matters.
- The older wave rules (tight-gap, pointless-click, exact "no way out") are no longer used for wave (still there for ship, robot and dash release timing).

# v2.1.19
- Wave: exact "can you be saved" search for tight spaces (the local version of Nathan's learn-the-level idea). When the quick search says there's no way out, the mod now runs an exact one over the next 30 ticks: every tick the button may be held or let go, paths that end up in the same spot merge, and it asks if any path lives. Three outcomes: it finds a way out (the quick search was wrong; your timing stands), it proves there is none (then the mod looks for the earliest tick within 12 where a way out exists, and holds your input to it), or it can't be sure (too many different paths, as in open space, or out of time; your timing stands). So the mod only moves a wave input when it has proof, and open space never takes over.
- The log summary shows how often each outcome happened.

# v2.1.18
- Pointless-click rule (v2.1.12) only applies when the click-now path would hit something within 12 ticks. In the Dec 15 log it delayed six clicks in a row by 16 ticks at the level start, in open space. Three reviewers voted on the wave changes: caps and ignoring far-off "no way out" passed 2-1 each; removing this rule outright failed 1-2, and "only when the obstacle is near" was the fix two of them proposed. Per-mode switches failed 0-3.

# v2.1.17
- The rescue release is gone (Nathan's request, Dec 16). The mod now never presses or releases for you in any mode: it only holds back a press or release you made, by up to the buffer window (wave: up to 12 ticks). v2.1.16's "rescue only within 24 ticks" rule is dropped with it.

# v2.1.16
- Wave "takes over for you" (Nathan, Dec 16). His Dec 15 log had wave inputs held 50-116 ticks (up to half a second) because the look-ahead said "no way out now" when the crash was 60-120 ticks away. Far-off verdicts like that are the least reliable (the search only tries a limited set of follow-up timings), and the player had in fact lived through almost all of them.
  - A wave input is never moved by more than 12 ticks (about 50 ms), whatever the Buffer Window says.
  - "No way out" is only acted on when the crash is within 28 ticks. Farther away, your timing wins.
  - Rescue releases (robot, ship, wave, dashes) only when holding would crash within 24 ticks; before, one fired with the crash 51 ticks away.
- Log summary now also counts, for every "no way out" verdict, whether you really lived through the next look-ahead (false alarms) or died, plus look-ahead steps per decision. Next round of logs will tell how often the look-ahead is wrong.

# v2.1.15
- Spider: the hidden player no longer presses an already-held button when it starts or rewinds. Nathan's Dec 15 log showed the spider prediction leaving your path 1-2 ticks after almost every input (15 of 22 matched with the old method, 21 of 22 when starting held without a press). In a spider that second press made it teleport again, so every "first tick you can be saved from" in spider parts was judged from a wrong path. Other modes are unchanged.

# v2.1.14
- Fixed the hidden player moving at half speed after a click (found in Nathan's Dec 11 log: 38 of 106 logged inputs had the hidden player move 0.52 per tick instead of 1.05 for the whole prediction). With Click Between Steps on, a click gets a half-size update, and these come in pairs; the step-size learner took "two equal in a row" as the real size and locked onto the half size until two full ones came. It now uses the most common size of the last 32 updates.

# v2.1.13
- Always-on play summary in the Geode log (no Debug Graph needed): every ~10 s of play with inputs, and on each death or quit, one "PIB summary" line: how many inputs were decided, how many went through as you pressed, how many were held and by how many ticks on average, how many times the look-ahead ran out of time (the mod then falls back to your own timing, which is what "the mod does nothing" looks like), decision time average and max, held re-checks skipped, and rescue releases. Behaviour is unchanged. This is evidence-gathering so the next fixes can be aimed at what actually happens in play.

# v2.1.12
- Wave: pointless clicks (Nathan's rule). For a click on a tick, the mod now simulates holding it until the tick before it would hit something, then letting go. If that ends up on the same path (same height, same direction, within 0.25 s) as never clicking, the click does nothing lasting, so it isn't sent there: it waits for the first later tick in the window where it does something and you can be saved, or goes through on your timing if there is none. Those ticks are blue on the Debug Graph.

# v2.1.11
- Wave timing follows Nathan's tight-gap rule, replacing the "same route" check. When your input survives only with more inputs soon after (dark green), the mod looks for the next run of ticks where a single input gets past the spot you'd crash at. If that run is tight (8 ticks or fewer), your input waits for the first tick of it. If it's wide, your timing wins, unless your input would hit a wall within 8 ticks, in which case it waits too. Inputs that get through on their own, and inputs when everything is red, go through as you pressed them. Applies to wave presses, and releases in wave, robot, ship and while dashing (dash orbs too).
- Debug Graph: blue now marks exactly the ticks where the mod would hold your input under that rule.

# v2.1.10
- Fixed the hidden player crashing on the spot in cube, ship and UFO parts (missing Debug Graph trail, "no tick in the window survives" for almost every ship input). The game gives your player three level settings when the level starts (2.2 physics changes, player squeeze, impulse fix). The hidden player never got them, and since v2.1.8 reads wall deaths, it died where you don't. It now copies them from you.
- Fixed inputs being held back when everything ahead is red. A tick counted as yellow ("changes nothing") when your path crashed before the comparison was finished, so the mod held your input to that tick and you crashed. Now it's only yellow if your path survives the whole comparison. With only red, your input goes through as you pressed it.

# v2.1.9
- Debug Graph: blue dots (Nathan's request). Blue marks ticks where your input would let you survive, but only with another quick input soon after (for example, click, let go, click again), while a later tick within the window gets past that spot with a single input and ends up on the same route. A click on a blue tick waits for that later tick. This rule already existed for real inputs (v2.1.6), but it couldn't work at walls until v2.1.8, because the early click flew through the wall and looked fine. Wave presses, and releases in wave, robot, ship and while dashing.

# v2.1.8
- Walls, take two. Reading the game's code showed why the hidden player never died on walls: it isn't a normal level player (it's set up like an editor player so it can't touch your jump stats), and for those the game doesn't destroy the player on a wall, a block's side or a squeeze. It only raises a "took damage" flag, which the mod never read. It reads it now, so walls kill the hidden player exactly where they kill you, with no guessing.
- v2.1.7's extra steps are gone: the game already runs its after-collision check inside the collision check, so v2.1.7 ran it twice, and its backup "inside a block" check called deaths where you just slide along a block's edge. That made the Debug Graph red almost everywhere in some wave parts.
- Fixed a crash when playtesting in the editor in any mode but cube: rewinding the hidden player made the game look for a level that doesn't exist in the editor. The mod now lends it the editor for that moment.

# v2.1.7
- Walls kill now (found by Nathan). The hidden player that tries out your inputs never died from hitting a wall or the side of a block, in any mode: the game checks for that in a separate step after its collision check, and the hidden player skipped it. A wave aimed at a wall flew straight through it. Every one of the 317 hidden-player deaths in the Dec 2 logs was a spike or hazard, none a block. So the mod called ticks green that lead into a wall, held a press or release into one, let go for you on the theory that holding survives through a wall, and judged two routes "the same" when one of them went through a wall. The hidden player now runs that step too, with a backup check (its middle inside a solid block counts as a crash).
- Debug log: hidden-player deaths say whether they were a wall/block side or a spike, and the stats line counts which check caught them. Your own deaths are logged with the object that killed you.

# v2.1.6
- Wave: the search for a way out threw away any follow-up click that crashes sooner on its own than doing nothing. Letting go and then pressing again a bit later is often the way through, so the mod showed red where you survive, thought holding was doomed and let go for you into spikes. Every candidate is now searched, longest-lived first.
- Wave looks ahead 0.6 s instead of 0.3 s, with up to 16 follow-up clicks, and tries every tick in the last 60 before a crash.
- Same route (Nathan's rule): two input timings take the same route only if, within 0.25 s after the later one, they end up at the same height (within a third of a block) heading the same way. Each route includes the follow-ups it needs, so "click now, let go quickly, press again" matches "click later" and the later click wins. The old rule (no obstacle between the paths) held a release 60 ticks and sent you into ceiling spikes.
- Moving and rotating objects are still treated as standing still.

# v2.1.5
- Debug Graph: a third color. Yellow marks ticks where your next input would change nothing (your path stays exactly the same for the next 30 ticks), for example a click in the air with no orb in reach. Green now means the input does something and you can be saved; red means it does something and you can't.
- Held inputs follow the colors: the mod sends your input on the first green tick in the window; if there is none, on the first yellow tick; if neither, when you clicked. So a click in the air that would do nothing waits for the first tick where it does something and keeps you alive (landing, an orb). Everything else is unchanged.
- Wave: when checking whether a later click can still save you, the mod tried later clicks only at a few spaced-out ticks before the crash (1, 2, 3, 5, 7, 10, 14...), so it missed exact timings that tight gaps need. It wrongly concluded nothing works, sent inputs as "no tick survives", and let go for you too early. It now tries every tick in the 40 ticks before the crash, closest first.
- Letting go for you now only happens on the last tick it works: if letting go one tick later still survives, the mod waits. Before, a weak search could make it let go 60 to 70 ticks before the crash.

# v2.1.4
- Windows only for now: the macOS build is no longer made.
- Fixed the main cause of the bad wave decisions: whenever the look-ahead rewound the hidden player to a moment where the button was held, it forgot the button was held, so a held wave went down instead of up. Every "what if I keep holding" check was wrong, which led to "no tick survives", needless waits and rescue releases into spikes. The hidden player now presses again after each rewind (with orbs out of reach) and keeps the rest of its press state.
- With Click Between Steps on, a click gets a short half-length update of its own. The hidden player used that short step for the whole look-ahead afterwards, moving at half speed. It now keeps the normal step size.
- Debug log: the second comparison now runs the hidden player straight through without rewinding, to confirm the fix.

# v2.1.3
- Diagnostics fix: v2.1.2 compared the game's sampled camera position, which only updates once per frame, so its path checks were wrong. Back to the player's real per-tick position. The per-input log now shows how far you and the hidden player move on each tick after an input, so a click applied partway through a tick shows up directly.

# v2.1.2
- More diagnostics for the drift between the hidden player and you. The v2.1.1 log ruled out a simple one-tick timing error and pointed at the game's Click Between Steps option, which applies a click partway through a physics tick. With Debug Graph on, the log now shows for each input: whether Click Between Steps is on, which step the game queued it for, when it was really applied, how far you and the hidden player moved on each tick after it, and the size of each player update.

# v2.1.1
- Diagnostics for the wave problems found in the Dénouement replay. The log showed that the hidden player's path left the real one within 1 to 3 ticks after nearly every input (by about 2 units), so its predictions were off from the start. With Debug Graph on, the log now compares three versions of the hidden player against your real path: the current one, one where your input lands a tick later, and one that doesn't press the button again when starting held. It also counts how many times the game moves your player per tick and with what step size. A summary is written every 10 seconds of play.
- Right after a spawn or respawn, the mod stays out of the way for 10 ticks. The hidden player kept dying on spikes that overlap the spawn point, which the game ignores.

# v2.1.0
- Wave: the look-ahead judged nearly every input fatal. The likely cause: it asked for survival over far too long a stretch (the whole buffer window plus 150 ticks), with a limited number of follow-up clicks, which dense wave sections can't meet. Each input is now checked over a stretch that fits the mode (wave 0.3 s, ship 0.4 s, others 0.5 s) from the tick the input lands on.
- Letting go for you is much stricter: only when holding on crashes, letting go yourself next tick or later can't save you, and letting go now survives the whole look-ahead on its own. Before, it could drop you into floor spikes.
- Wave: the 100 ms "time to react" rule is gone. An early input now waits when a later tick in the window gets past the spot where it would crash, through the same opening (an early click into a gap). Waiting only to hit the same wall later doesn't count, so open space and straight sections are left alone.
- Dash orbs: while dashing, releases are timed like wave in every mode (cube too), and the mod can end a dash for you if that's the only way to survive. A press onto a dash orb uses the cube rule.
- Debug Graph also logs what killed the hidden player for each held or rescued input, and warns in the Geode log when the hidden player's path left yours or it crashed where you survived.

# v2.0.1
- Debug Graph: dots no longer stay grey. Ticks it has already checked are kept from frame to frame while you follow the same path, so each frame only checks the new ones and every dot gets colored within a few frames. It starts over when you press or release, or leave the predicted path.

# v2.0.0
A ground-up rewrite. You stay in control, and the mod only steps in when an input would kill you or was clearly early.
- Cube, ball, UFO, spider, swing, and presses in robot and ship: a press goes straight through if a later click (at any timing) or an orb can still save you. Otherwise it waits for the first tick where you can be saved. If no tick in the window works, it goes through as normal. Letting go before a held press was sent still gives you a tap on that tick.
- Wave (presses and releases), and releases in robot and ship: the mod works out how long you'd survive for each tick in the window. An input that would kill you waits for the tick that survives longest. An input that's fine goes straight through. An input that only survives with a quick correction waits for a later tick that survives longer, but only if that tick goes through the same opening; if it takes a different route, yours wins.
- Robot, ship and wave: if you're holding and letting go is the only way to survive, the mod lets go for you on the last tick that still works. It never presses for you.
- Spam detection is gone.
- Settings cut down to Enabled, Toggle Hotkey, Buffer Window and Debug Graph. Survival distance, look-ahead time, reaction time, per-mode switches and the old engine are now built in.
- Buffer Window is in physics ticks, with the time it covers shown under the name: 1 to 120 ticks (up to half a second), 16 ticks (about 67 ms) by default.
- New Debug Graph: dots along your upcoming path for every tick in the window (green survives, red doesn't), plus why the last input was held or sent.

# v1.7.0
- New fast look-ahead (Fast Look-ahead setting, on by default). The hidden look-ahead player is saved on every tick, the same way practice-mode checkpoints save you, so each candidate tick and each follow-up input starts from its own tick instead of replaying everything before it.
- Paths that end up in the same spot on the same tick (same height, speed, mode, ground state, button and orbs used) are merged, and their result is reused. A cube press anywhere in mid-air, or two jumps that land on the same block, are now checked once.
- Follow-up inputs are searched properly: the ones that don't help are dropped, the rest are tried best first and with backtracking, and the search stops as soon as a way out is found. It also tries more follow-up timings than before (15 instead of 8).
- Debug Log now shows how long each decision's look-ahead took (steps, ms and microseconds per step), and double-checks every fast result by replaying it the slow way. If a fast result is ever wrong, it logs a warning; please send that log.
- Turn Fast Look-ahead off to get the v1.6 look-ahead back. Dual mode with one button for both players still uses the v1.6 look-ahead.

# v1.6.2
- Fix: an early cube jump (e.g. into a triple spike) went straight through again in busy levels. The look-ahead ran out of time before it could check later ticks, and then let the input through.
- Cube, ball, UFO, robot, spider and swing: the mod now only checks "can you survive if this goes through now?" and, if not, checks again on each following tick until it can. That's far cheaper than checking the whole buffer window up front, so a longer Survival Check is affordable. The check tries a tap first, then holding, then follow-up inputs. A held-back input is sent once you can survive, once waiting stops helping, or when the buffer window ends.
- Wave (and ship/spam): a press that works right away is never held back unless the later tick is proven to survive too. Running out of look-ahead time, or no clearly better tick being found, now sends the input right away instead of picking a later tick that hadn't been checked. This could make you hit a wall after a press that would have survived.
- A look-ahead run cut off by the time limit no longer counts as a way out for follow-up inputs unless it got past the death it was fixing.

# v1.6.1
- Cube, ball, UFO, robot, spider and swing: a press (or robot release) is now only held back if it would kill you no matter what you did afterwards. If there is any way to survive after it (any later inputs, at any timing), it goes through right away. Wave keeps the clear-tick timing; ship keeps "only near death".

# v1.6.0
- Spam detection: when your last 4 presses/releases came fast (Spam Speed, default 110 ms apart on average), the mod stays out of the way. Releases go through right away and are never held longer than you, and presses only wait if they would kill you before you could react. Works in every mode; made for wave spam.
- Ship: by default ship now works the same way all the time (Ship Timing: "Only near death"). Holding a bit longer in ship builds up speed, so the old timing often held your press or release back and sent you higher or lower than you wanted. Set Ship Timing to "Full timing" for the old behaviour.
- Spider: the hidden look-ahead player's teleport lines were being drawn in the level, so one click looked like several teleports. Its effects (spider teleport lines, pad bursts, portal/size/dual circles) are no longer shown.
- Cube, ball, UFO, spider, swing: the mod no longer holds longer than you after you let go. There, holding longer could only add an action you didn't make, like a spider teleport or cube jump when you land. Holding longer is now only used where hold length matters: wave, robot, and ship on Full timing.
- Lag spikes: each press/release now has a time limit for looking ahead (Max Look-ahead Time, default 4 ms). When it runs out, the mod uses what it found so far, or lets the input straight through. Each simulated step is also a little cheaper.

# v1.5.3
- Fix a crash when playtesting in the level editor: the hidden look-ahead player's jumps were counted through the level (PlayLayer), which doesn't exist in the editor.
- The hidden player's jumps no longer add to the level's jump count in normal levels either.
- The mod now works in editor playtests too. There, hazards don't kill you, so a hit on the hidden player counts as its death.

# v1.5.2
- Orb timing: when a press would use an orb right away, it now only goes through on that orb's best timing (survives, with the fewest extra presses, or lives longest). An early click on an orb that has to be hit late waits for the late timing.
- Two orbs where the first must be skipped: a click on the first orb waits for the second one if that's within the buffer window.

# v1.5.1
- Orb combos: when judging a press, the mod now counts a fresh press on the next orb (e.g. a black orb right after a yellow one) as something you'll do, at any timing on that orb. Pressing the first orb is no longer held back just because holding through the second orb would kill you.
- On an orb, the look-ahead only ever adds a press, never a free release.

# v1.5.0
- New timing rule: a press or release now goes through on the earliest tick that is clear, instead of the tick that survives longest. A tick is clear when no later tick in the buffer window gives you clearly more room, and you can still save yourself afterwards.
- Tight gaps: an early click into a gap still waits for the tick that threads it.
- Open space: clicks go through right away, so wave spam is no longer pushed to the edges.
- Orbs count as a way out: if pressing an orb at some point in its timing would save you, you count as savable.
- Applies to every game mode, and to both players when one button moves both.
- New Reaction Time setting (1–120 ticks, default 16 ≈ 67 ms) sets how much extra room counts as "clearly more" and how soon after an input you're expected to act again.
- If no tick is clear, it falls back to the tick that survives longest, as before.
- Fix: orbs in your path no longer glow early. The hidden look-ahead player's touches were lighting them up, and could also turn off the glow of the orb you're in.

# v1.4.1
- Dual mode: when one button controls both players, the timing now keeps both of them alive (it used to only check player 1).

# v1.4.0
- New timing model: when you press or let go, the change reaches the game on the tick within the buffer window that keeps you alive longest (earliest tick on ties). Early presses wait for the best tick; early releases extend the hold to the best tick.
- The mod no longer cuts a hold short, and never makes up a press you did not make.
- Settings: Buffer Window (1–240, default 16) and Survival Check (30–480, default 120) replace Lookahead Frames.

# v1.3.1
- Fix a jump sometimes getting through one tick too early: the rule now compares against holding up to 12 ticks (50 ms) later, not just the next tick.

# v1.3.0
- New core rule: every tick you hold jump, the mod checks whether "hold this tick, then let go" would kill you. If it would, and waiting a tick would help, the game does not see your button on that tick. This stops jumping too early and holding too long, in every game mode.
- The mod never presses for you: the early-press replay and held-back presses are gone.
- One "Lookahead Frames" setting (1–480, default 120) replaces the buffer window and lookahead distance; the hotkey overlay shows it with milliseconds.

# v1.2.0
- Survival lookahead: a hidden copy of the player is run ahead through the game's physics. Presses and releases that would kill you sooner than acting a little later are held back to the best tick in the buffer window (latest, middle or earliest safe tick). Works in every game mode, including wave.
- Presses that would kill you no matter when they happen (e.g. a deadly orb) are dropped.
- Per-game-mode on/off settings.
- Debug log option for lookahead decisions.

# v1.1.0
- Toggle hotkey now shows a brief top-left overlay: "PIB", Enabled/Disabled, the window size and its length in milliseconds.
- Buffer window range widened from 2–32 to 1–240 (up to 1 second in physics ticks).

# v1.0.0
- Initial release: early-press buffering for ground jumps and orbs, 2–32 frame window, physics-tick or rendered-frame timing, F8 toggle hotkey.
