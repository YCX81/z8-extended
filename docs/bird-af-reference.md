# Bird AF: Constants and Parts

The code of `modules/bird-af` carries no comments. Here is what each constant means and where its value comes from, and what each part does. The design is in [architecture.md](architecture.md).

## Constants of the rules

`modules/bird-af/rules/bird_tune.h`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `SIGMAS` | `3.0` | Scatters within which two things are one and the same: one in 370 lies farther off by chance. Every gate that asks for "the same" uses it. |
| `SURE` | `1.28` | Scatters of its place that count against the bird before it is called sharp: one place in ten lies farther off than that to one side. |
| `SURE_STAYS` | `.5` | ... and while it is called so: three in ten. Well below the other, else the answer goes on and off with every reading. |
| `WRONG` | `.1` | One time in ten "in focus" may be wrong: the same share as in `SURE`. |
| `BY_CHANCE` | `.05` | One in twenty: what is rarer than that is no chance. A search and a jump of the distance both ask it of the readings that agree. |
| `KEPT` | `10` | Looks, answers or readings over which the time from one to the next is averaged. |
| `LOOK_PX` | `384.0` | Px across one look. |
| `SOURCE_PX` | `1024.0` | Px across the picture that looks are cut from. |
| `LOW` | `{ -5, -1 }` | The finder; first value while AF is released, second while it is held. By class where there are six; least sum of the looks at a candidate. |
| `SMALLEST` | `{ 8, 8, 1, 1, 8, 8 }` | Px of 384 x 256. |
| `SLACK_MS` | `900` | Ms after the last look that saw a candidate until it is dropped. |
| `FITS` | `1.2` | Oddness up to which a hit can be the bird. |
| `TIE` | `.7` | ... and up to which it is the bird without doubt. |
| `ALIKE` | `1.6` | ... and as long, up to this factor. |
| `SPREADS` | `3.0` | A hit shorter than a third of the bird is a part of it or another thing, at any time: open wings span up to three times the length of the folded bird, and nothing else makes it that much shorter from one look to the next. |
| `SAME` | `.6` | Two boxes whose middles are nearer than this part of the longer one, and that differ by less in length, lie at one place. The one answer to "is it there" for candidates, tried places, hits and the head. |
| `GUST_MS` | `50.0` | So long a bird goes on turning the same way. |
| `UNKNOWN_MS` | `5.0` | A new thing has the speed that so many ms of the greatest acceleration give, either way. |
| `OWN_LEAPS` | `6e-5` | Lengths/ms²: the greatest acceleration of a flying bird until the lens has said how large it is; then 3 g at its distance and focal length (`LEAPS`). |
| `SPEEDS_UP_MS` | `170.0` | Ms of that acceleration that give the speed a bird is expected to have before anything is known of it: 5 m/s, the level flight of a small bird. |
| `WALKS_MS` | `(SPEEDS_UP_MS / 10)` | Ms of it that give the speed from which on a bird has set off: .5 m/s, more than a walk or a turned head. `gets_away` adds twice what is not known of the speed. |
| `PUSH_LASTS` | `100.0` | Ms in the mean that a flying bird goes on accelerating the same way: a beat or two of a small bird. From 70 to 500 ms the five test clips come out the same within 1 % of the pictures. |
| `SURE_WAY` | `.25` | Lengths of the bird: with less than this unknown of its place the course places the frame. |
| `OVERRULED` | `6` | An answer so many times its error off the course says that the patch has slid onto something else: its ways are forgotten, the places seen stay. From 6 to 12 the clips come out the same. |
| `LONG_STEP` | `32` | Ms over which the turn of the camera is taken for the speed of the ground: two measures of it. |
| `STIRS` | `.25` | How fast the last errors say how much a thing moves. |
| `BEYOND` | `4.5` | An error of so many times what was expected opens the filter: the bird has turned or taken off. |
| `STILL` | `.01` | The least of the greatest acceleration that any thing is given: a bird that sits. |
| `NOD` | `.4` | Lengths, besides what the bird can have gone, that a head alone takes the box along. |
| `SCENE` | `.5` | The scene has moved by a shift that leaves half as much unexplained as the best other one, or less: of 728 measures on the clips of the library one in 200 of those was off by more than 2 px of 576. |
| `FOLLOWS` | `.25` | Of a change of the way of the camera, the share that a bird in the picture does not go along with: 0.11 to 0.25 on three bursts. |
| `GREY` | `.02f` | Square of the greys by which the sums of a plain sky differ for nothing: rounding and noise. |
| `FLIES_MS` | `150.0` | Ms over which the way of a flying bird is averaged: two beats of a small bird. |
| `WAFTS` | `.003` | Lengths/ms: slower birds hover, land or drift, and need not go head first. |
| `SIZE_PACE` | `.3` | How fast the size of the held bird follows its boxes. |
| `VISIT_ZOOM` | `1.5` | The most that the finder enlarges for a look at a candidate. |
| `FOLLOW_FILL` | `3.0` | The bird gets this part of the window. |
| `FOLLOW_ZOOM` | `1.5` | ... and the most that it enlarges for the held bird. |
| `FINDER_SHARE` | `.5` | The evidence, log-odds. |
| `LOOK_SHARE` | `.7` | What each look of the examiner adds of what it says. |
| `ALIKE_MS` | `62.6` | Two looks at one bird agree in their scatter the more the closer they follow each other: e^(-ms / `ALIKE_MS`), .45 at 50 ms as `EYE_SHARE` has it. The scores of the finder for one bird, less their mean over 3 s, agree by .47 after 33 ms, .30 after 67, .24 after 100 and .11 after 200, on 28 plays of the clips. |
| `NEWS_APART` | `.379` | What a look `APART_MS` after the last one brings by that, (1 - a) / (1 + a) at 50 ms: it counts `LOOK_SHARE`. A look sooner after counts less, one later more, up to one whole look. So evidence grows with time and not with the number of looks. |
| `APART_MS` | `50` | Ms from the picture of one answer to the next look at a bird that is proven, followed in the picture, not missed and without doubt. In every other case the next look goes out at once. |
| `SETTLED_MS` | `100` | The same for a bird whose eye is settled (`EYE_SURE`) and that does not fly: its looks bring little news, and the picture tells its place in between. In the flight tier a bird on its way gets the next look at once. |
| `FORGETS_MS` | `1000.0` | So long what a look has said of a place counts: a bird that comes, goes or is taken over by another is judged anew within a second. |
| `LEAST` | `-1.8` | The most that one look says against a bird. |
| `TOP` | `5.0` | The most that the looks at a thing add up to. |
| `TRUST` | `1.0` | What a lock brings along. |
| `YES` | `0.0` | Sum that takes the lock. |
| `OFF` | `-1.0` | Sum that ends the one of a thing that is not proven, after so many looks in a row that saw nothing there. |
| `BLIND_LOOKS` | `2` | A look that sees nothing says 50 to 1 that there is no bird. One that sees something and gives it a low score says 7 to 10 to 1, and says so of a bird that is hard to see each time: low scores alone end no lock. |
| `VISIT` | `-1.5` | Least sum for a visit of the finder; the first one is free. |
| `PLAIN` | `500.0` | What a hit of the examiner alone counts for the finder. |
| `SURE_LOOKS` | `3` | Looks that prove a bird: it is held for as long as it is in sight. |
| `SURELY` | `1.5` | Mean of the looks at a bird that nothing takes the lock from while it is in sight, and that stays when AF-ON is pressed again. From here on birds have a mean ten times as often as leaves, trunks and stones: 84 % of the birds come to it and 2 % of the others, counted on 720 birds and 350 other things in photos; 0.3 is a trunk as often as a bird. |
| `VIE_AHEAD` | `.6` | Mean of the looks by which another has to be ahead. |
| `COVERED_MS` | `250.0` | A wing or a twig in front hides a bird or its head that is still there: the slowest wings beat twice a second and hide it for half a beat. For so long at the most a part that is not seen counts as being in its box, less when the bird moves; the lock itself stays by a3. |
| `BIRD_PX` | `120.0` | The looks of the examiner; length of the bird in a look. |
| `PAST` | `2.0` | The most that a look enlarges. |
| `LOOK_MS` | `58.0` | Ms from one look of the finder or the examiner to the next, until they have come: from then on it is measured, each for itself. |
| `LOOKS` | `6.0` | So many looks ahead a place is foretold at most. |
| `LASTS` | `150` | Ms for which the piece of the bird holds that the tracker looks for, and for which the held bird goes on by its speed after it was last seen or followed: three looks of the examiner. A bird that another one covers goes on for the time set in a3 longer (`more`): it is out of sight behind something that is known, not lost. |
| `MARGIN` | `.25` | ... and this share of its length on both sides. |
| `WIDEN` | `.5` | Once a look of the examiner has not seen the held bird, the next one is wider by this with each miss. A picture in which only the finder misses it leaves the look as close as it is: the bird is where the last look saw it and where the picture has it since. |
| `GUEST` | `0.0` | Sum of a candidate that is looked at beside a bird that is certain. |
| `IDLE_ZOOM` | `2.5` | A search look, and tiles across and down. |
| `IDLE_TILES` | `3` | Tiles across and down of a search in the automatic area. |
| `AGAIN` | `{ 1, .75, 1.35, 1.8 }` | Windows after a silent look. |
| `VIEWS` | `{ 1, .7 }` | Windows, in turn, for a candidate that the examiner has not seen. |
| `BLUR_PACE` | `.5` | The disk of the lens, as the examiner sees it, lengths of the bird; what a look changes of the mean. |
| `BLURRED` | `.1` | Of its length: a disk below it is a sharp bird. True of 1 % of the birds in focus, of half of those with a disk of .15 to .25 and of 78 % of those with more. |
| `BLUR_LEAST`, `BLUR_SAYS` | `.05`, `5.0` | The disk of a bird is at most the first, in its lengths, and so many times what the examiner says: it says too little of a strong blur, the more so of a small bird. So on 105 pictures of 14 clips, each blurred by .02 to .45. |
| `BLUR_NONE` | `.004` | Below it all looks are as sharp. |
| `SHARPER` | `1.5` | A look has to say so many times as much blur as another before the two tell apart. The place in focus never did so against one off it, in 840 comparisons; with 1.25 it did in one of a hundred. |
| `LOOK_ERRS` | `.25` | How far two looks at one place differ, in logarithm, until they have told it: what is said of a blur errs by a share of it. |
| `SPOT` | `.02` | Of its length: a blur that no look can tell from none, so places so near to each other are one. |
| `TURNS_MS` | `1000.0` | The head; a bird on a perch turns its head about once a second: an estimate, not measured on the camera. Half as long the place of the last head says something. |
| `SIDE_NEAR` | `.22` | Lengths within which two heads are one place on the bird: the tips of open wings are .25 off its middle. |
| `SIDE_TOP` | `4.0` | The most that speaks for a place: two sure heads in a row elsewhere take it. |
| `SIDE_GONE` | `.05` | What a look `APART_MS` after the last one takes of the sum that speaks for the place of the head. |
| `SIDE_GOES` | `.3` | Share of the way that a place goes to a head seen there. |
| `SPEAKS_LOW` | `.1` | Weight from which a head draws the place that far; a lighter one draws it less. |
| `SPEAKS_MOST` | `2.5` | The most that the score of one head weighs. |
| `ALONE` | `.4` | The least weight of such a head. |
| `LEADS` | `1.2` | What must speak for a place before the head is shown. |
| `EYE_LEAST` | `.2` | The least chance that a look shows an eye that is there. An eye that is seen counts in full; a look without one counts as `ln(1 - v + v e^says)`, with v this chance. |
| `EYE_PX` | `48.0` | Px of a head in the look from which an eye that is there shows; at half of that none does. |
| `EYE_BLUR` | `.17` | Lengths of blur of the bird at which no eye shows. |
| `EYE_SHARE` | `.4` | What each look after the first adds: one agrees with the next by .45, whether they are right or wrong. |
| `EYE_SURE` | `2.3` | Ten to one for or against the eye moves the frame, and nothing below. |
| `TRY_LEAST` | `-2.0` | Trials of the focus while nothing is held. |
| `TRY_LOOKS` | `2` | Hits that a candidate needs for a trial, or one and a good look. |
| `RING` | `1.6` | The reading of the phase cells, um; cells around the box. |
| `SHRINK` | `.85` | Share of the box, across and down, in which cells are on the bird. |
| `PX` | `4.35` | Um: a pixel of the sensor. |
| `SHORTEST` | `100000.0` | Um: no bird is shorter, the smallest with its tail is 9 to 10 cm long; this says how large it can be in the picture where the lens does not. |
| `ROUND` | `.08` | Radius of the head in lengths of the bird: 0.05 of a heron or a duck, 0.07 of a tit, 0.1 of an owl, and more of one that comes towards the camera; its body has three times that. |
| `ROUNDER` | `.35` | By so much of it a head is rounder or flatter than that: the span of those birds. |
| `NECK_NEAR` | `.4` | The head is nearer than the body by that much of the length of the bird at most: the stretched neck of one that comes. |
| `NECK_FAR` | `1.4` | And farther by that much of it: one that looks away has its head .55 of its length behind the near side of its body, and appears .4 of that long. |
| `NARROW` | `1.2` | Half a layer, in scatters of a cell: width of a group and distance of two. |
| `GROUP_LEAST` | `.5` | Weight that a layer needs on the bird. |
| `GROUP_SHARE` | `.12` | ... and its share of all the weight there. |
| `SOFT` | `.1` | Added to the shares on the bird and around it before they are compared. |
| `OLD` | `.6` | What a picture counts against the one after it. By pictures and not by time: the way of the bird is taken out, and where they are rare each is needed most. |
| `KEEP` | `2.5` | Scatters between two cells from which a leap parts them: chance does it one time in eighty. |
| `LINE_ERRS` | `.08` | How far a line of a cell scatters for the error that the camera states for it. From 2 700 pairs of lines of one camera, whose stated errors run over two decades. |
| `LINE_LEAST` | `44.0` | ... and at least, 1/256 of a step of the phase: the same pairs. With both, .32, .08 and .02 of the pairs lie more than one, two and three scatters apart. |
| `SHAPE` | `330.0` | Ms from which the shape of the bird is learned: about as long as it holds its head between two turns. |
| `NOISE_TRUST` | `2` | ... which counts as so many cells, or as so many sets of three readings: it can be off by more than half. |
| `NOISE_LEAST` | `16.0` | 20 is the least of two cameras . |
| `NOISE_MOST` | `700.0` | ... and 416 the most, at ISO 16000. |
| `RECENT` | `300` | So many cells, readings or looks, of late, make a mean: then it is known to 7 %. |
| `TREMOR` | `30.0` | Um by which all cells of a picture err together, which no number of them takes away: 28 to 31 on two cameras, whether a cell scatters by 20 or by 72. |
| `TRIPLES` | `60` | Sets of three readings, of late, that tell how far the readings scatter: a second of them, known to a tenth or so. |
| `SWING` | `1e6` | The filter over time; The next six are of the bird itself, um/s; in the focus they are that times the square of the magnification; by which the speed of a bird changes within a second: 1 m/s, a tenth of 1 g all the time, as in level flight . |
| `STEADY` | `5e5` | ... half of it for one that flies steadily. |
| `TURNS` | `4.5e6` | ... of one that takes off, turns or brakes: 1 g for a fifth of a second. |
| `CALM` | `1e4` | ... of one that sits: the photographer who holds the camera sways by some 5 mm/s, twice a second. |
| `WALKS` | `5e5` | The speed itself of a bird that sits, walks or swims, one in three is faster: a wader walks at 0.2 to 0.5 m/s, a duck swims at 0.5 to 0.7. |
| `FLIGHT` | `1e7` | What is read for the first time may have: a bird at 10 m/s. |
| `FALLS` | `9.8e6` | Um/s2, 1 g: what a small bird turns and brakes with all the time. How long readings may be averaged, and how old one may be to say how far they scatter, follows from it and the magnification. |
| `KEEPS_MS` | `{ 30000, 500, 300 }`, `{ 10000, 2000, 300 }` | Ms that a bird goes on sitting, flying its way and turning, before it does one of the other two. A press is too short to tell it, so it stays an estimate of how birds behave: the first three below the shutter time of flight, where it sits and flies from twig to twig, the others from there on. A bird on its perch stays for many seconds; a take-off, a turn or a stop is over in a third of one. Two or three readings outweigh it. |
| `GATE` | `6.0` | Scatters of the forecast, while the bird is not known: a small one at a magnification of 0.06 that comes at 3 m/s is 0.18 mm nearer after two pictures, five of a good reading. |
| `TIGHT` | `.5` | What is left of the gate once it is: three scatters, one reading in 370 by chance; more lets something in front through. |
| `ASTRAY` | `.05` | How many of the readings scatter `WILD` times as far as the others, until they have told it themselves: one in twenty, counted as twenty readings. Single cells of a camera on a stand did so in 7 to 40 % (500 mm f/5.6). |
| `WILD` | `2.6` | How far a stray reading scatters against the others: middle of the cells of the same recording, half of them between 2.0 and 2.7. |
| `SHARP` | `(3 * PX)` | Sharp or not; um of focus per f-number, both ways: a disk of 3 px. |
| `DEADBAND` | `.2` | Of it, for which the lens stays where it is: a disk of 0.6 px, which nobody sees. |
| `UNSURE` | `.5` | Of the error of the place, for which it stays as well, as far as the bird sits: the lens does not follow scatter, and does not wait on a bird that has left. |

- `BIRD_TUNE_H`: The settings of the bird recognition and focus. They belong together: one is right only beside the others. Those that belong to the networks come with them: struct bird_net in bird.h.
| `GAPS` | `3` | In the dynamic area, so many empty readings of the point after one of another distance are gaps in that other thing. |
| `LESS` | `2.0` | Times the scatter of a reading of the first class: where one of the second begins, until its own has been measured. |
| `YOUNG` | `2` | How many first readings of a thing can be taken back by the one after them. Of three readings two that agree are the majority; more would let a bird that leaps start over for ever. |
| `EACH_MOST` | `200.0` | Ms: a longer pause is none between two readings. |
| `LOOKS_FIRST` | `5.2` | Readings that every place gets on the way of a search, in good light: when two in three are good, five hold two that agree 19 times of 20. As many misses begin one after a press; twice as many when something has been read since. |
| `LOOKS_DARK` | `4.0` | Up to so many times as many where the cells scatter more than a depth of focus, by the square of the scatter: the same certainty needs so many more readings. |
| `STANDS` | `4` | Readings without a step after which the lens has reached its end, and for which a find is waited for. |
| `SHAKES` | `6` | Samples by which the picture may shift and still be the same: a camera held in the hand. |
| `GRAIN_GREY` | `2.0` | Greys that a sample scatters by at least. |

## Course of a flying bird

`modules/bird-af/rules/bird_course.c`

One solution over the last sixteen observations (`BIRD_SEEN`), as a Gaussian process: the speed over the ground at first (`fast`), and an acceleration of the strength `push` that fades with `PUSH_LASTS`. An observation is a place (`from` 0) or a way from one picture to another. Each new one solves for all of them again, 10 × 10 by Cholesky.

- `turned`: Where the ground lies in the picture at a time, from the measures of the turn of the camera (`bird_camera_way`, 16 of them). `turns` adds one; an axis that could not be measured goes on by the speed and is filled in later (`fills`).
- `on_ground`: A place in the picture as one over the ground. `kept_in`: the speed that keeps a bird in the picture, the most likely one before anything is known.
- `when`, `both_at`, `moved`, `speeds`, `pushes`: How place, speed and acceleration at two times go together. `both_at` takes the two ends of a way at once.
- `moves_on` in `bird_rules.c`: What a look has seen goes in as one place. Where the head is recognised at another place of the bird, the places seen before go along by that way, so that it is not taken for a flight.
- `goes_so`: The solution: place, speed, acceleration, and the scatter of place and speed.
- `sees_way`: One more observation; a new way of the same patch replaces the last one. `forgets`: takes out what is older than the turn of the camera is known, or all ways of the patch.
- `solves`: The rows of the solution (Cholesky) for what has been seen. A row stays as long as its observation and all before it do (`struct bird_solved`), so a new picture costs one row.
- `OF_AN_ANSWER`: The oldest answer leaves the course whole: its place and its way.
- `on_way`: The place at any time, before or after the last observation.

## Records of the rules

`modules/bird-af/rules/bird.h`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `BIRD_INVALID` | `0x7FFFFFFF` | No distance, as in the firmware. |
| `BIRD_ROOM` | `48` | Things known at once; the one unseen for longest makes room; AF area; parts 7, 6, 10, 11 of the firmware. |

- `BIRD_H`: Birds on the Z8: recognition with two networks, and the focus on the bird. The finder is the network of the camera; it looks at the whole picture or at a part of it. The examiner runs on the second accelerator and looks at an enlarged crop. What both say is collected as evidence (log-odds) for each thing in the picture; the one that gathers enough takes the lock. Every picture: bird_patch_find -> bird_goes the image tracker takes the bird along Whenever a network has something to say, or nothing to do: finder -> bird_step examiner -> bird_answer bird_aim, else bird_between the next look of the examiner bird_window, bird_trial what the finder and the focus do next One reading of the phase cells: bird_read -> bird_follow Without an answer of the examiner the lock, the head and the focus go on with what is known. All memory belongs to the caller: zeroed once, then started with bird_start and bird_focus_start. The code has no data of its own, does not wait, and calls nothing. Boxes are fractions of the picture (3:2).
- `bird_hit`: 0 4 5 body, 1 head, 2 3 eye; `out` is scratch; score 0..1000. What the examiner says besides: whether it is a bird, log-odds, and how far out of focus it sees it, lengths of the bird.
- `bird_thing`: Everything known about one thing in the picture.
- `b`: head and eye: where they were seen last.
- `score`: last and best score of the finder.
- `w`: mean size; the picture that the examiner takes, how many parts it has, and the plane of `coarse` behind the one that says whether it is a bird.
- `v`: speed, widths and heights per ms; `xx`, `xv`, `vv`: how sure place and speed are; `stir`: how much of the greatest acceleration it uses.
- `taken`, `known`: when the picture was taken in which it was last seen, by a look; by a look or by the image tracker. `gaze`: its head shows an eye. `was`: it was proven before it leapt.
- `zoom`: of the look that saw it last.
- `looks`: evidence: sum of the examiner's looks, and their mean.
- `beside`: seen at its own place next to the held bird, in one picture and of its size: another bird, whatever comes after.
- `seen`: when a network saw it last, ms; when the last map was read, and how long after the one before, ms.
- `seen_at`: window in lengths in which the examiner saw it.
- `skull`: place of the head on the bird, lengths from its middle, and what speaks for it.
- `eye_sum`: what the looks say together for an eye on the head, log-odds.
- `blur`: mean of the last looks of the examiner, lengths.
- `headed`: when the head was seen last, and when it was found at another place on the bird, ms; 0: never.
- `live`: 1: in use, 2: and needed until the call ends.
- `cls`: certain: the mean of the looks has been that of a bird beyond doubt; followed: the image tracker saw the held bird go to this picture; has_head, eye: the last look showed them; eye_on: the bird shows its eye.
- `bird_part`: middle and size in px of 384 x 256.
- `bird_look`: t: the look of the finder before it; What belongs to the two networks and comes with them, at 0x200 of the file of the examiner: scores in thousandths, evidence in hundredths of log-odds, and how the examiner is run and read. Offsets are those of the work memory; the picture lies at 0. A part whose input is not where its source left it gets that source halved, the largest of each 2 x 2. An output has `channels` planes: for each of its `anchors` boxes, `step` planes apart, place, size, whether something is there, and the six classes. What lies behind them is left alone, `way` with it; 'BAF1'; planes that are read of each box.
- `tag`: CRC-32 of the finder that the numbers were found with; bytes of work memory.
- `keep`: score that keeps a bird, by class: AF released, held; from struct bird_net; stay when all else starts anew.
- `first`: score that makes a candidate.
- `finder_says`: 1, score, above 850, head alone.
- `examiner_says`: 1, body, head, both strong; the last one is not used.
- `fine`: cells of 16 and of 32 px.
- `out`: what the last call hands back.
- `win`: window of the finder.
- `ask`: mean size asked for, px.
- `point`: AF point; size of a wide area in phase cells.
- `area`: pictures from look to look; AF-ON; the settings in force; looks of the finder.
- `obj`: the held bird, its place in the pool and its number.
- `ms`: when the picture of the last call was taken, and that of the finder's look before.
- `rest`: places that the focus has tried.
- `bird_plane`: A picture: the luma plane, where the fraction 0 lies in it, and how many of its pixels make the whole width and height.
- `bird_patch`: line, weight: work of the scaling; The focus.
- `bird_cells`: The phase cells of one picture as the camera read them. `first`: the first column of 256 px; `step`: px from one column to the next, 256 or, where the camera reads finely, 128; `strip`: which third of the cells this reading measured, 0 the upper one. `d` and `rank`: distance and rank of each.
- `bird_map`: those cells, the box of the bird and that of the part that decides, px of the sensor, and how far the bird has gone since, um.
- `passed`: the strip that this reading measured does not lie on the bird, so the reading says nothing for it and nothing against it. `BIRD_BESIDE`: under a point, another strip beside it was read. `BIRD_BLANK_BESIDE`: so was that one, and it read nothing: a lens too far off to read anything stays so (`searches`).
- `bird_cell`: um; weight on the bird and around it.
- `bird_way`: place and speed, um and um/s, and their scatter.
- `of`: `by`: the part of the bird that decides.
- `as`: how the bird is followed: see bird_follow_as. `strays`, `weighed`: the share of the readings that scatter far, and of how many. `luck`: how likely the readings elsewhere agree by chance. `pace`: the part that one reading has in the mean of the last ones.
- `swing`: how much the speed of a bird changes that nothing is known of yet; the gate when the doubt began, um.
- `sharp`: what a sharp picture allows, and for how much of it the lens stays where it is, um; the magnification, or more.
- `size`: of the bird on the sensor, um; how far it can go back for each um across, and how far its head does for each um2 of the way beside its front.
- `aim`: the part that decides, in the last reading.
- `noise`, `said`: scatter of one cell, um, and its square as the camera states it; see `scatter`. `rough`: that of a reading, the square.
- `shape`: how the bird runs around the part in the frame, as sums over its cells; the square of what that leaves open there, um.
- `is`: the bird, and what is in doubt .
- `since`: when it began, ms.
- `itself`: it began where the bird can have gone by then.
- `off`: how far the readings of the last moments lie off the place, and when the last one was, ms.
- `way`: the same bird, taken to sit, to fly its way and to turn; `likely`: how likely each of the three is by all readings so far.
- `met`: when it was read last, ms. `held`: the square of what was not known about its place then, um: a reading has to agree with that, or with a second one.
- `flies`: At its last reading the bird came nearer or went away by itself, which no background does. Only then is a nearer limit set: a lens that rests on the background has to be free to come to the bird.
- `side`: 0: the lens is with the bird; -1, 1: with something nearer or farther .
- `from`: ... and where the bird was then, um, and when that was, ms.
- `bird_again`: AF-ON was let go or pressed once more: nothing of the bird before counts .
- `bird_stays`: ... but for one that is proven, was seen in the last look and lies where the AF area asks for it: then nothing starts anew.
- `bird_in_sight`: 1: a network has seen the held bird just now.
- `bird_proven`: a bird is held and the examiner has seen it often enough.
- `bird_window`: out: middle and zoom of the next look of the finder.
- `bird_ahead`: the way of the held bird by its speed from one time to another, `LASTS` ms from its last sight on at most: by then it may have turned. `bird_speed`: the speed of the held bird, widths and heights per ms.
- `bird_picks`: AF-ON or the half-press in 3D-tracking: what the AF point lies on becomes the subject. 1: that is the bird that was held already.
- `bird_marked`: Nothing recognized lies under the point, but something with detail does: it is held as it is, `plain`.
- `bird_pointed`: What is held is such a thing. Frame and focus stand on the marked patch, not on a box of a network.
- `bird_known`: The picture has the picked thing at `at`, `by` from where it was expected.
- `bird_centre`: Middle of the held thing in the picture of `ms`. `bird_turned`: moves a place on with the turn of the camera; 0: the turn between the two times is not known.
- `bird_moves`: the image tracker has found the bird so far from where it was expected, with this error, `way_ms` after the last picture in which it did.
- `bird_reach`: how far from its way the bird can be after `way_ms`, widths.
- `bird_pans`: how far the scene has moved in this picture; `known`: 1 across, 2 down.
- `bird_across`: how fast the bird moves by itself, widths per ms; 0: no faster than its errors and a bird on foot, or not measured for `COVERED_MS`. Bird and scene are compared over the same time, from one measure of the scene to the next (`stood`: where the bird was at the last one), and only where the image tracker has gone with the bird: a jerk of the hand moves both, and against the scene of 50 ms ago the bird alone would seem to move.
- `bird_sets_off`: 1: against the last measure of the scene the bird seems to move by itself; the scene is measured at the pace of a flying bird until it is known.
- `bird_scene_cut`: the sums of the greys of a picture. `bird_scene_find`: how far they have moved since the picture before.
- `bird_goes`: a new picture: whether the image tracker saw the held bird go, and how far.
- `bird_step`: the hits of the finder: now, and when their picture was taken; 1: they show the held bird.
- `bird_aim`: 1: a look of the examiner; out: middle and width.
- `bird_between`: the same while no new look of the finder is there.
- `bird_answer`: the same for the examiner.
- `fast`: the shutter time of the photographer has reached the flight tier. `bird_flies` asks for it.
- `leap`, `doubted`: where the finder has the bird that leaps, and since when that waits for the examiner; `leap_at`: when the picture of the leap was taken; `answered`: when the examiner last answered; `tells`: its look out covers both places of a leap; `untold`: when such a look last showed no bird.
- `bird_trial`: 1: a candidate for the focus while nothing is held; there: the number of the one that the lens has reached; barren: of the one at which a search found nothing.
- `bird_in_area`: the box touches the wide area, or there is none.
- `bird_blur`: how far out of focus the examiner sees the held bird, lengths of it.
- `bird_next`: where the cells of the next reading go.
- `bird_read`: the distance of the bird where the frame stands: at the middle of `aim`, its part `by`.
- `bird_read_point`: the distance under a single point without a bird. `bird_read_area`: that under the points of dynamic-area AF.
- `bird_follow_start`: the next reading starts anew.
- `bird_read_stock`: the distance of the original, where the module reads no cells.
- `bird_lens`: f-number, magnification and step of the lens, and how far from its place for infinity the bird is in focus (`extends`, um): what counts as sharp, how deep a bird can be, how close the lens can stand, and how a way at one speed bends.
- `bird_bends`: by how much more than its speed of now the focus goes in the next h seconds.
- `bird_in_focus`: the framed part is in focus; ago: ms since the reading; lens: its place now, um; was: the answer before.

## Which bird, head and eye

`modules/bird-af/rules/bird_rules.c`

- `age`: steps since its place was known.
- `new_thing`: A new candidate, or 0 when everything in the pool was seen just now. A thing keeps its place in the pool until `sweep`.
- `again`: The finder has seen a candidate again; a head on it leaves the body where the examiner has seen it.
- `odd`: How badly a box fits the held bird: how far both its edges have gone the same way (`together`; one edge alone is a wing), and its size against the mean.
- `shares`: When two birds cross, a hit of either network belongs to the one whose way it fits. Before the held bird looks for its own, each neighbour that was seen beside it (`beside`) takes its body, with the head and the eyes in it. The two are shared out together: of all ways to share, the one whose oddness adds up to the least, that of the neighbour and that of the best body left for the held bird (`left_for`), counts. A bird that is left without a body costs `TIE`. A lone body where both stand goes to the bird that it fits better; only when one look cannot tell them apart, by less than its scatter, to the one that was seen last, for that is the one in front (`hidden`: missed, seen before the other one was, and their boxes touch).
- `goes_along`: A second body at the place of the neighbour's that fits the held bird no better than the neighbour's own does is the same bird found twice, and goes with it. `left_for` counts none at that place for the held bird, so that a neighbour does not take one of two bodies that both lie on the held one.
- `bird_covered`: The held bird was not seen in the last look, and a neighbour stands before it. It goes on along its own way, and the image tracker, which would go on with the bird in front, does not follow. `waits_behind`: it has the time set in a3 for that, until it is seen again.
- `covers`: What the neighbour does to a place, as a square: where the boxes overlap the edge that a look sees may be that of the other bird. Two that a network cannot tell apart (`same_place`) err by up to a length. In both cases it errs by no more than the way that one bird goes against the other in `LASTS`: the error keeps its side as long as the birds overlap and does not average out, and two that sit side by side do not disturb each other.
- `body_of`: The body among the hits that is the held bird, the best fit first; `keep`: the score that it needs unless it lies on the bird, by class, or 0. A hit of another size is a neighbour, or both in one box, and so is one at another place where the image tracker has just seen the bird go: it counts once two looks in a row have not shown the bird itself.
- `on_place`: A place that the focus has tried.
- `body_on`: The body that holds the marked place, the one whose middle is nearest to the last one. A hit elsewhere is another subject, however sure.
- `on_point`: The AF point lies on this box, or a fifth of its size beside it.
- `shows_bird`: The networks have enough for a marked thing to be a bird: the same `YES` that any bird takes the lock with. Up to there their boxes only add to the sum, and frame and focus stay on the mark: a first box may lie on the tail or on half of a wing.
- `gives_up`: A picked thing is never let go because nobody recognizes it.
- `cut_off`: The box ends at a border of the look that is none of the picture: the bird goes on outside. As near to it as boxes scatter.
- `on_a_body`: A head that touches a body of the same look, one that may start a candidate itself.
- `starter`: The i-th of 2 n hits that may start a candidate, bodies before heads without one; 0: this one may not.
- `sum`: That this is the bird: the best hit of the finder and all looks of the examiner.
- `speed`: A new place gives the way per look, half and half with the one before.
- `strays`: How far off the foretold place may be. `learns`: What an error says of place, speed and `stir`; one far beyond what was expected changes the speed by as much as bird and camera can have done since, and the rest was an error of the last place. `sees`, `settle`: A look has seen the thing; a box that has changed its size says less of the place. `unsure`: Of a new thing nothing is known but its place.
- `another`: On this place a candidate is known already.
- `takes`: The box is that of the held bird; one that looks different or stands elsewhere has to prove itself again. What the image tracker did not see of its way gives its speed; a whole box gives its size, slowly, for wings open and close.
- `may_lock`: A candidate in the area takes the lock with enough evidence. From a held bird it does when its looks say more in the mean, by VIE_AHEAD and over as many looks, for single ones go up and down; not in the sum: the held one gets more looks. What has had no look yet has no mean, and gets its look first. One that is certain and in sight is not up for it: a bird that turns its back says less than its neighbour that shows its face.
- `let_go`: The held bird is one of the candidates again, with what speaks against it; a head alone: the bird is about three times as long.
- `fresh`: The bird can hardly have turned its head since then.
- `eye_in`: The best eye in a head; 0: none.
- `eye_says`: What a look says for the eye, and against it, log-odds. Below the even score a look says no more than no eye at all.
- `eye_visible`: How much of an eye the look could have shown, 0..1: few pixels on the head hide it, and so does a bird out of focus.
- `speaks`: What a head counts by itself; an eye in it says as much again.
- `eye_proves`: What a look counts for or against the eye: an eye that is seen in full, a look without one by the chance that it could have shown it.
- `behind`: What speaks against a head at the rear end of a bird that flies: birds fly head first.
- `find_head`: The head has one place on the bird, in lengths from its middle. A head seen there, or where the picture has carried the last one, speaks for the place and moves it; one seen elsewhere speaks against it, and takes over once nothing is left. So a wing that looks like a head for one look changes nothing, and a bird that turns round has its head back after two. While two heads contradict each other the body decides. The eye comes and goes when all looks together say so, never by one alone: its score goes up and down from look to look. A look that could not have shown an eye says little against it. by: 0 the finder, 1 the examiner; width: of the window it looked through; a faint one counts where nothing else looks like a head.
- `o`: the first look at a head counts whole.
- `turn`: the search: the middle, one of four corners, and the whole picture between them; around the AF point outside the auto area; the camera asks for the mean of this size and the last; the bird may be anywhere.
- `z`: the zoom of the last hit.
- `asks_first`: Below the flight tier a bird that leaps is shown to the examiner before the frame follows; not when the examiner is silent, and not when the image tracker has lost the bird where it was. One that the examiner could not tell goes with the finder.
- `find_bird`: The held bird in this look; 0: missed; a head alone keeps it: one on the bird, or one near the last head, which takes the box along.
- `find_others`: Bodies become candidates, and heads without a body.
- `weigh`: The evidence fades, and who has gathered enough takes the lock; of several in one look the one that shows its eye.
- `bird_in_area`: Wide areas take birds that touch them; a followed one gets one more cell all round. `cell`: the size of one in the picture, half as large again in DX; `CELL_PLAIN` is the full sensor.
- `show`: What the display, the focus and the image tracker get from the last look.
- `saw`: one that has just taken the lock was seen, too.
- `window`: The width of a look; n >= 0: the window in which the thing was seen, and others in turn after a silent look.
- `min2`: never wider than the finder looked when it saw it.
- `tile`: The k-th tile of a search in rows and columns.
- `look_at`: Keeps what the answer will need: it may come after the next look of the finder. `about`: how much of the picture round the thing is kept with it, by its size and by how far it can have gone.
- `bird_aim`: With a look of the finder: the bird until it is proven, and every other time the best of the others; beside a bird that is certain, one that may be a bird as well, and none beside a proven one in the flight tier. After a leap the old place and the new one together. Without a bird the best candidate, or a search; once the lens has reached the one that the focus tries, every other look goes there.
- `v`: one that has had no look yet goes before one that is no sure bird; a proven bird gets its look on the next picture.
- `gets_away`: The bird moves over the ground faster than it walks.
- `does`: What the held bird does, in one table of states: not proven, hidden, astray, changing its look, away (in the flight tier alone), its eye settled, or not. `bird_between`: On a picture between two looks of the finder: the bird, as many ms after the picture of the last answer as the state has in `rests`.
- `still_there`: A body lies at the place of the bird: in the flight tier it has then not gone elsewhere, to its mirror image on the water for one.
- `said`: what a look says about one thing.
- `skull`: a candidate that is a head alone.
- `gain`: What a look adds, by how much news it brings after the last one (`told`).
- `found`: Hits that are not the target become candidates; the finder has not seen them, so its part of the sum stays low.
- `follow`: A look at the held bird.
- `judge`: A look at a candidate; 1: it takes the lock, which nothing can that the look does not show. Others on the body that the examiner just boxed are the same thing; the finder has looked again since then, and the candidate has gone on; the held bird is brought along by the picture.
- `bird_trial`: While nothing is held the focus goes to a candidate: a blurred bird cannot prove itself, so the picture has to become sharp there first. It stays there as long as the candidate is seen, for what is sharp now shows what it is. It goes on when nothing was read there, when the lens was there and the candidate is gone, or when it is sharp and another one has clearly more for it. Such a place is left alone until there is clearly more for it than there was then, by `VIE_AHEAD` (`bars`, `barred`). A candidate has the number that it keeps as the bird, so the focus goes on where it is when it becomes the bird.

## Distance

`modules/bird-af/rules/bird_focus.c`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `CELL_WIDE` | `(CELL_W * PX)` | Um: the width of what one cell measures; it is the same where the cells stand 64 or 128 px apart. |
| `CELL_HIGH` | `(CELL_H * PX)` | Um: from one row of cells to the next. |
| `FLAT` | `(STRIP_H * PX)` | Um: the height of what one reading measures: a third of a cell. |

- `SHARE`: what a picture counts against those after it; what a cell belongs to.
- `past`: The map of the last picture, or of an older one.
- `part`: The part of a cell, or of what is smaller, that lies between two borders.
- `whole`: What a cell counts against one of 256 px: half where the columns stand half as far apart, for two of them then lie on the same place.
- `place`: The place of a cell: its column, and its strip among all strips of the picture; three readings of different strips have different places.
- `corner`: The upper left corner of a place, px of the sensor; `cell_at`: that of a cell of the map.
- `share_of`: The share of a place that lies in the box b, of which `of` counts.
- `touch`: Two ranges share a part.
- `has_read`: Whether cell i says anything: its rank is 0 or 1, as the stock firmware wants it. The rank only says whether a cell counts; how much, `counts` does.
- `covered`: The share of a place that lies on the bird. What lies on the part that decides does, also at the edge of its box, as far as the head there fills it: a strip that holds a small head and the sky beside it reads the sky.
- `placed`: The k-th value in order, by parting the values round it. `at_share`: The value at a share of them.
- `sort`: The cells by their distance, over whole numbers of the distance and the place in the list.
- `moved_on`: The cells of a picture that count, on the bird or off it, moved along with the bird since. `pool`: those of the last pictures as one list, by the distance.
- `depths`: At how many distances the four lines of a cell lie: sorted, a line belongs to those before it where it is no farther off than the bird can lean over the height of the strip and than both scatter. One distance: the cell says what the camera made of it. Lines that all lie closer than the surest of them scatters are one without any sum.
- `surrounds`: The cells of a map near the bird, once: distance, share on the bird, and whether they lie beside it. One whose lines part is there once for each distance; `part` is the share of its lines that lie there.
- `settles`: Of a cell whose lines part, the lines nearest to where the bird is count from now on, in this picture and in those after it. The layer tells where that is, at a single point the way so far. Not known: the cell says nothing.
- `scatter`: How far a usual cell of this bird scatters (`noise`): the median of what the camera states for its cells (`errs`, `said`). On a camera indoors the cells kept to what it states from 16 to 120 um, with nothing left over that was the same in every picture. Cells of one place are not compared from picture to picture: a bird that flies shows them another part of itself each time, and its wings and its edge would pass for scatter. Whether the readings scatter by more than the cells say, the readings tell (`scatters`).
- `counts`: What a cell weighs against a usual one: by the inverse of the square of its error. A good cell tells the distance of a bird better than ten poor ones, so in dim light the mean of the cells errs by half of what it does when all count alike.
- `pool`: Running sums over the cells by distance: what lies before a cell. Every map is sorted when it comes, so the pool is their merge.
- Of a cell whose lines part each distance has its lines for weight, which is the area that it covers; once it is settled which of them is the bird, it has the whole cell, so a twig that comes across a bird does not outweigh it while a line is free. `per` adds up the cells whatever their share: that a layer is there at all one line can tell.
- `layer_of_bird`: About where the bird is: cells of one distance are a layer; one that is frequent on the box and rare around it is the bird. It tells the bird from twigs and background, and does not say where to focus. 0: there is none; the largest first, each further than `tol` from those before it.
- `way`: weight times distance from a to b; it hardly touches the bird; from the part before to this one; another part: how it runs there is not known yet, and it can be nearer or farther than the one before by what a bird goes back on the way there; the cells of the last pictures count together, those of the older ones moved along with the bird; sums over them by distance.
- `bent`: The square of what a bird can go back beside a place, um of focus; r: the square of the distance from there on the sensor. Two things bound it. At the magnification m, what lies z behind the eye comes into focus m \* m \* z behind it, and what lies z beside it lies m \* z beside it in the picture: a slope of 45 degrees goes back by m um for each um across, which is `steep`. And a ball looks as round in the focus as in the hand, however large it is in the picture: r / (2 \* radius), or `bow` \* r for the head, and nothing on a bird is rounder.
- `leans`: `steep` and `bow`, from the magnification that the lens gives and from the bird, where there is one: it is not shorter than the shortest. A magnification larger than the bird allows is none.
- `seen_at`: What a bird does at so many um/s, seen in the focus.
- `aside`: How far the middle of cell i lies from a place on the sensor, um; returns the square.
- `spread_from`: What hangs together with cell `start` among the open cells: it goes from cell to cell without a leap, by the errors of the two. A poor cell gets no more room than a usual one of the oldest picture: it must not join what lies apart. The cells of a piece stand one after another in f->line, from `at` on, and are no longer open; gives where the piece ends. `pieces` keeps the two ends of the piece it chooses.
- `pieces`: Which cells are the bird where the frame stands, by the mean of its last pictures as far as they say the same. None is farther off the layer of the bird than a neck reaches; the others fall into pieces that hang together. The one with most of that layer is the body. Another one is the head, or what a twig leaves of it, when it ends with the box: what goes on beyond it at the same distance is a twig or the ground. Smaller than half a head and nearer than the body it is a leaf. Of the two the one nearer to the place counts, for the other lies elsewhere in depth. A picture measures one strip of every cell, so the pieces are made of the places of the last pictures together, and the size of a head is counted over the strips that they have measured.
- `c`: distance, weight, and how much of that lies outside the box, by more than its own error.
- `e`: from its part at the place to that beyond the box; ... and what lies beyond can lean another way from there on.
- `on_piece`: How much a cell of this picture lies on the piece that is the bird; 0: not at all.
- `surface`: The distance of the bird at the middle of the part in the frame. Beside that place the bird leans one way and goes back on all sides, so a mean of the cells there lies behind it. How it runs is one thing with three numbers, the lean to the right, the lean down and the bow, and holds for longer than a picture: it is learned over SHAPE ms, beginning with what any bird can have. What this picture alone says is how far away that surface is. A cell counts by its scatter and by how far the bird can be off such a surface there, which is the same in all its cells and in each of those pictures: in good light the cells on the head decide, in the dark the good ones among many. Gives the square of its scatter, 0: no cell reads the bird; f->blind is the square of what is not known of the shape, which no further reading takes away. A cell that lies farther off than the bird can go back there, by more than `KEEP` of the errors of the two, belongs to another layer and is left out: a poor cell between bird and leaves joins them into one piece, and the leaves right behind the bird would pull the distance back.
- `ball`: the head or the body, um, and how round it is.
- `lean`: 1 / square of how far each number is off the first guess: a lean is 45 degrees at most, whichever way, all as likely: half of that in each direction.
- `share`: of the time from which the shape is learned; the camera reads every 8 ms at most.
- `r`: in the mean, for a cell reads its whole area.
- `near`: lean and bow end with the head .
- `t`: that errs the same way in every cell and reading.
- `f`: the rest of the bird is one thing: it is off as a whole; nobody knows yet whether it moves; One that flies can stop or turn within a second, however steadily it went; it grows with every reading that does not count, and would let the other layer in before its time; a bird that is known; nothing to go by; or gone before the next order can answer: a reading is 35 to 48 ms old when it comes.
- `take`: A new map gets the box of the bird and its part; the older ones move along with the bird.
- `bird_read`: The distance of the bird in its box `b` at the middle of `aim`, the part `by` of it that the frame shows; v is that of the camera, for the first reading. BIRD_INVALID: none, the focus goes on as before; `passed` says whether that is because the strip of this reading does not lie on the bird.
- `bird_read_point`: The distance under the point `at` of single-point AF: of the cell whose strip lies there. A reading of another strip has passed it, and says whether a cell there reads something. v: that of the camera, where the cell says nothing.
- `wide`: what a bird goes back from one cell to the next is still one layer.
- `way_from`: What is read at d for the first time, and may fly already; n: the square of the scatter there.
- `bird_follow_zooms`: At infinity the lens stands at 0 with every focal length, so another focal length multiplies place, speed and gate by the square of its ratio. `errs`: how far that may be wrong; it is added to the scatter and not to its square, since every step of one zoom errs to the same side.
- `bird_follow_from`: The bird is at `at` as far as is known, and nothing before counts.
- `bird_follow_again`: AF-ON on the bird that was followed a moment ago: what is known of its way stays and has grown older; old pictures and old doubts do not count.
- `bird_walks`: What a bird on foot or swimming goes in h seconds, um of focus.
- `allowed`: Whether the looks leave the bird that distance (`can`). `barred`: a cell on the bird read beyond; when no other is left the reading has passed the bird by, which starts no search.
- `calms`: The same bird come to rest: its place stays, its speed is that of one that sits, walks or swims.
- `odds`: How likely a speed is among birds as fast as that.
- `starts`: A bird of which nothing but this is known: it sits, flies or turns, by how well each fits its speed.
- `starts_over`: One reading alone cannot tell a stray from the bird, and with the next one 8 ms later the way between them would pass for a speed. No bird goes that far in the time, so where the second lies beyond the errors of both, the place starts at the second (`young`: how often that can still happen), and the lens takes the new way without the speed.
- `blend`: One bird out of the three, by how likely they are; its error holds how far they lie apart.
- `forecast`: All three go on for h seconds, each with the change of speed that it stands for, and any of them may become another by `KEEPS_MS`; one that comes to rest does so without the speed that it had. Once the bird is seen to move in the picture, one that was taken to sit may as well fly or turn, and its speed towards the camera or away from it may be as large as the one across; what was known of one that flies stays.
- `weighs`: The reading d is of all three; the one that foretold it best becomes likelier. A share of the readings scatters `WILD` times as far, and how many do is learned from them in the press (`strays_by`), so a stray one moves the place less and says less about which of the three is right.
- `goes`: It goes on for h seconds; its speed changes by `swing` within one. What comes at the lens at one speed bends in the focus, since the distance behind the lens goes with one over the distance before it: x = `extends` is x / (1 - v h / x) after h, and the speed that by the square (`bird_bends`). At 10 m before a 400 mm lens a bird at 15 m/s is 130 um further after 60 ms than a straight way says, twice what f/5.6 leaves open.
- `all_go`: The three go on, each by its own change of speed, and are one again by how likely they are. So a bird that sits near by does not count as one in level flight.
- `reads`: The reading d is of it.
- `bird_follow_as`: How the photographer wants the bird followed, and what is known of it (`struct bird_manner`). wait: ms that something else has to last, by a3. sure: the examiner has seen the bird sharp since the lens got to this distance, so its distance is known and defended. looked: a look has been taken since the lens got here. covered: the head or the eye in the frame is not seen in this picture, so what is nearer than it is a wing or a twig before it and changes nothing. own: a bird, not what lies under a point. swing: how much it turns and brakes, by the custom setting. across: how fast the bird moves by itself across the picture, um per second at its distance, 0 while it stays. The picture shows a start two or three readings before the distance does.
- `scatters`: How far the readings scatter, from the readings: the middle one of three against the line between its neighbours, which leaves out where the bird is and how fast it goes. The larger of this and of what the cells say counts: a few readings can lie close together by chance, and cells differ: on one still scene neighbours scattered by 28 to 294 um. A single stray counts as three scatters at most.
- `hears`: Whose distance is read now: another thing, or the original, starts the scatter anew.
- `opens`: The mean of the last readings lies off by more than three of its scatters: the thing is elsewhere, and the filter takes the readings for more until it is there. The same when another part of the bird is read, by as much as that part can lie nearer or farther.
- `paces`: Over how long the mean of the last readings is taken: as long as a bird that turns with 1 g stays within what the scatter of so many readings leaves open. Long for a small bird in the distance, short for a large one near by.
- `chance`: The mean of the last readings lies off the place by chance: one time in six by more than the root of this.
- `late`: By how much more they lie off it the place is late: the square of that.
- `can_be`: Whether the bird, expected at `from`, can be at x after h seconds without a reading: off by no more than it is deep and three scatters, those of the place, of how late that is and of the turn that the bird can have made in the time.
- `returns`: Whether the bird is back at x after something else took the lens: it can have gone there, and it is not on the side where that stands.
- `agrees`, `casts_doubt`: The longer nothing was read, the wider the gate, and the first reading after that may lie on anything in it. One that the place as it was known at the last reading (`held`) would not have let in waits for a second that agrees. After a start nothing was known, so the second reading is no gap.
- `jumped`: A reading far from the forecast is followed for itself, and takes the place of the bird once so many agree that chance does not explain it (`luck`: how likely that many would lie so close together over the range in which readings come, below `BY_CHANCE`). At once, when it is the bird: it began where that can have gone since its last reading or since something else took the lens (`itself`), or it moves along the lens by itself and the bird has flown within the time set in a3 (`flew`). Moving alone does not make it the bird of a perch: a branch that sways before it moves too. Anything else has to last by a3 where the distance of the bird is known, and so has what stands farther where no look has told yet whether the bird is sharp here: what lies behind a bird shows through whenever the box slips.
- `o`: one stray reading does not end it.
- `bird_follow`: Place and speed of the bird. sent: where the last order leads the lens by now; reach: the nearest and the farthest place that the bird can have reached; all um x 256. What reads nearer than that is in front of the bird, and the lens passes it over. out: place for the lens, its speed per ms, both um x 256. `goes_back`: a reading whose time lies before the last one takes the places back by their speed, and nothing becomes less sure.
- `bird_lens`: What the lens says: the f-number, and with it what the photographer sees as sharp, um of focus both ways; the magnification, or more, and the um of one step: the lens stands within half a step at best, so the dead band is never less. Until the cells have said how far they scatter they count as good as one depth of focus: the camera measures in parts of a phase, and what those are in the focus goes with the f-number. A camera at rest in daylight had 70 to 73 um, f/5.6 has 73.
- `bird_on_its_way`: The lens goes towards the place of the bird and is not there yet. Readings that say nothing on the way start no search.
- `bird_in_focus`: The part in the frame is in focus now, and not at the last reading: the lens as it stands is off the place that the bird has reached since (ago), by less than a sharp picture allows, nine times of ten. At 3 um/ms a bird is 100 um on by the time that its reading is worked out. What is not known about its place counts against it once each: the scatter, which goes with every reading, the shape, which does not, and by how much the readings show that the place is late. A lens that stands right there can be off to either side, as if it stood .4 scatters away. lens: where it is now, um; was: the answer before, which goes only when seven times of ten are not left. Without a new reading, or with readings elsewhere, the bird may have left the way that the filter knows: its error grows with the time, and once readings are in doubt so does the chance that it has left (`leaves`), by the time that has passed and the chance that so many readings stray. More than `WRONG` ends it.
- `bird_reached`: The lens stands at the thing: the last reading was there, and it is sharp. `bird_within_sight`: the thing lies so near the lens that the cells must be able to read it, three errors of its place (`errs_now`) included; when they read nothing there, something hides it.
- `flies_off`: It comes nearer or goes away by itself, faster than a bird on foot and by three errors: nothing between the bird and the camera does so, so it is the bird (`side` ends).
- `finds_to`: How far off the lens the phase cells find a thing, um: half the width of a cell in px of blur, at the f-number in use. A point blurred to `b` px lies whole in its cell at 1 - `b` / `CELL_W` of all places; on the way through the focus that makes as many readings as if every one up to half a cell came.
- `bird_read`: What one reading says: `d`, the distance; `rough`, it is of the second class; `passed`, it did not look at the place in question; `spread`, how far it scatters; `blind`, what the shape of the bird leaves open.
- `bird_read_point`: The cell under a point. One that lies beside it never gives the distance, in a search neither: what stands there is not what the photographer points at.
- `bird_read_area`: The dynamic area: the cell under the point; where it says nothing the mean of those around it that agree with the distance so far; where there is none so far the nearest one that a neighbour backs (`backed`). When the point reads another distance, the others that still read the old one speak in its place for the time set in a3 from when the cell under the point last agreed with it (`centred`), and after that the point alone. So a bird that the point slips off for a moment is held, a bird that the point comes onto gets the focus, and leaves behind a small bird, which the point never read, hold nothing. A point that reads nothing has no other opinion: while the others have the bird, that time begins anew, so a twig that swings through the point waits for all of it. Only the first three empty readings (`GAPS`) after one of another distance are gaps in that other thing: they renew nothing, and once the time is over the others are silent in them, so a small bird that is read only now and then before a hedge gets the focus. Before the first focus only a distance behind the held one waits; a nearer one is taken as in `jumped`.
- `centred`: when the cell under the point last agreed with the distance, ms; `gaps`: the empty readings that still count as gaps; `centre` of a reading: the cell under the point agrees, or it says nothing while the others have the bird.
- `bird_errs`: The scatter of a reading, by what it says itself and by what readings of its class have shown.

## Search

`modules/bird-af/rules/bird_search.c`

One search for every lens. It takes nothing from a table of lenses and learns nothing: its pace follows from the f-number, the scatter of the cells and the time between two readings.

- `looks`: How many readings every place needs, by the scatter of the cells: a miss says less in the dark.
- `bird_search_hears`: `each`: ms since the last reading, below 0 when its time steps back; both count. A reading, a miss, one that looked elsewhere, or one while the zoom turns, which ends the count: misses say something only while the picture and the focal length stay. Under a point a strip beside it looked elsewhere, whatever it reads, and does not set the pace: that follows from the readings of the place itself.
- `slow`: Whether every place gets twice as many readings from the start: where the photographer has a bird that sits, with twigs before it. In flight the first way across is the fast one.
- `bird_search_due`: Whether so many misses are no longer chance: `looks` of them after a press, twice as many when something has been read since.
- `bird_search_begins`: From the place of the lens, towards where the thing went, else towards the nearer end, and towards infinity when the lens does not tell its ends: on a long lens that is the shorter way for all but the closest birds.
- `bird_search_finds`: Whether the readings of this search agree, each within three of its own scatters: how likely so many of them would lie so close together by chance (`BY_CHANCE`), over the range in which readings come. A reading far from the lens is wrong by a part of its way that nobody knows; it agrees with none and only shows the way. The lens goes there, and what is read from nearby decides.
- `first`: The nearest place at which a bird of this size in the picture can be, if it is `SHORTEST` 100 mm long and shows half of that, as from the front (`FROM_FRONT`; `by_size`): image size over real size is the magnification, and that says how far the lens stands from infinity. A bird of 1 mm on the sensor of a 500 mm lies within 10 mm of it, one of 3 mm within 30. A search begins there, a lens that stands nearer goes to it at full speed, and only when it has gone to the far end as well without a find does it go on to the near end (`whole`). It is an order, never a bound: a bird that is half hidden looks smaller and is found in the second part. Not for a thing that the owner has marked, and not where the lens reports no distance.
- `stood`: On a lens that does not say its ends a leg ends when the lens no longer follows. The time it waits at a reading for a second one does not count for that, so a stray reading that lies behind the end neither ends a leg nor holds it up for longer than the wait.
- `once`: Without a bird a search goes each way once: that pace already gives every place the readings that light and scatter ask for, and then contrast AF has its turn. A bird that comes in the middle ends that (`meets`): the slower passes then go over what was passed before it came.
- `bird_search_goes`: The phase of a search says where the lens goes. `BIRD_SEARCH_OUT`: from where it began to one end. `BIRD_SEARCH_ACROSS`: to the other end, over what has not been searched at this pace. `BIRD_SEARCH_OVER`: nothing was found; back to the last place, until the picture changes, the lens zooms, a reading comes or AF-ON is pressed. `BIRD_SEARCH_OFF`: the filter leads.
- `pace`: The lens passes twice the range in which it finds things in `looks` readings, so every place gets that many. Each way across that finds nothing makes the next one half as fast, down to `LOOKS_FIRST` times `LOOKS_DARK` readings; after that one the search is over.
- `leg_ends`: The lens stands at its end, or it stands against its order for longer than it takes to answer: at the end that it says, or anywhere when it says none, as a lens on the FTZ does.
- `sweeps`: The next step of a way. For a reading that nothing has confirmed yet the lens stops, ahead of it or just behind it, for `STANDS` readings and the time it needs to turn.

## How sharp the bird looks

`modules/bird-af/rules/bird_sharp.c`

The phase cells tell the distance of what stands out most, and that is not always the bird: a small or plain one before leaves gives them little to read. The examiner sees the bird itself and says how blurred it is. It does not say to which side, and of birds in general it does not say it well; but of one bird that keeps its place the sharper look comes from the place nearer to it. So two places compared say on which side the bird is.

- `struct bird_spot`: A place where the lens stood when a look was taken, the logarithm of the blur that was seen, and how many looks said it.
- `bird_sharp_sees`: One look more. The looks of one place count together; what they differ by there is the error of a look (`errs`). All fade as birds leave their perch, by the first of `KEEPS_MS`, and are gone when the bird moves (`stays`). `best`: where it looked sharpest. `can`: where the bird can be. Against every place that looked worse, by `SHARPER` and by three errors, it is on the side of the best one, up to the middle.
- `bird_sharp_bare`: Around the only place that was looked at, and more than once, the bird is not, if it is blurred there: what the cells read there is a twig before it. Only below the shutter time of flight: a bird that flies can be blurred by its own way.
- `bird_sharp_here`: The bird is as sharp at the place of the last look as at any other: no other looked sharper, and so many looks would have told it by three errors. Then what was read here is the bird, and the memory of where it stood before is given up (`side`).
- `bird_sharp_goes`: The places go along with a bird that walks or swims, at that pace at most.

## Motion of the picture

`modules/bird-af/rules/bird_motion.c`, `bird_vector.h`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `BY` | `PATCH / SMALL` | Samples of the piece in one of the coarse look. |
| `NEAR` | `3` | Samples round a coarse place in which its fine place is looked for. |
| `EDGE` | `16` | Samples that a load may read beyond a row. |
| `CHANCE` | `.22` | In flight a place that explains a twentieth of the piece or less (r²) is none. |
| `FAINT` | `100` | A coarse place with so many times the doubt of the best one is not looked at in full: with it the scatter of the find would be a hundredth larger. Each counts by the height of its peak between the coarse samples (`rises`): beside one of them a true place loses more likeness than a wrong one that lies on it. |
| `FULLY` | `.999` | More likeness than that is not taken from the height of a coarse peak. |
| `DOWN` | `96` | Rows of the picture that the way of the scene is measured from: every fourth (`SCENE_ROWS`) of the 384. The way comes to a part of a row, by the parabola through three sums. |

- `VECTOR`: Loads and stores of one vector in one instruction. The firmware is built with `-mstrict-align`, since a word that is not aligned faults in memory that is not cached; with that flag the compiler turns `vld1q_u8` and `vst1q_u8` into sixteen moves of a byte. An `ld1` or `st1` of bytes needs no alignment anywhere.
- `rows_of`, `sample`: n x n samples of the plane, each the mean of k x k px; at the edge the last px counts on. One and two px have a path of their own.
- `model_of`: A piece as the comparison reads it: signed, in its order, with its sum and the sum of its squares.
- `compare`: The three sums of a piece and a place, in whole numbers. `like`: how well they fit, -1 to 1: the coefficient of correlation, with a grey of scatter at least.
- `area_of`, `bird_piece_area`, `bird_cut_area`, `bird_look_area`, `bird_rest_area`: What a step will read of the picture, before it is copied.
- `bird_piece_cut`: Keeps the piece around a place of this picture; `size` is that of the head, a fraction of the width.
- `bird_piece_find`: Whether the piece is in this picture, and where: at a third of its fineness everywhere within `bird_piece_steps`, which follow from how far the bird can have gone, then the `TOPS` best places in full (`climb`, `peak`: to a part of a sample). Places that are `FAINT` beside the best are left. How far the bird can have gone says where to look, and what is found at the edge of that counts by its likeness: a bird that has just leaped is there, and the next best place would be another thing. It is there when the best place is likelier than all others and none together.
- `like_middle`: The likeness for the steps of the flight tier, weighed by a bell towards the middle of the piece (`bell`). At its corners lies the ground, which goes another way.
- `bird_crop_take`, `bird_crop_cut`, `bird_crop_find`: The same for the crops: one out of a plane, a piece out of it, and the place of a piece in it, 0 below `CHANCE`, else `(1 - r²) / r²`; `holds`: `lasts` of that place.
- `lasts`: Samples that the piece can be shifted from its best place before it is unlike itself, in the direction in which it holds worst: from the curvature of the likeness there, the smaller of its two main ones.
- `profile`, `slide`, `bird_scene_cut`, `bird_scene_find`: The way of the scene: sums of the greys across and down in lanes and floors, without those that the bird covers, and the shift at which two pictures differ least.

## The stock firmware from outside

`modules/bird-af/bird_camera.h`

- `STOCK`: Calls a routine of the stock firmware by its address, with up to eight arguments; those left out are 0. The module reaches the memory and the code of the camera through this file alone.
- `OTHERS`: The six further arguments that a hook hands on as they came.
- `in_dram`: The address lies in the memory of the camera, so it can be read.
- `byte`, `half`, `word`, `wide`, `put_byte`, `put_word`: One value of the camera, 1, 2, 4 or 8 bytes.
- `start_task`: Makes a task and starts it: C 3.11. `rest_task`: lets it wait for so many ms.

## Records between the tasks

`modules/bird-af/bird_link.h`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `BIRD_SUBJECT` | `5u` | Birds, as the subject setting counts. `bird_is_subject` compares it with the subject in effect, `z8_subject_in_effect`. |
| `BIRD_NONE_MS` | `500u` | A worker silent for so long has stopped: the stock firmware goes on. |
| `BIRD_ANCHOR_VA` | `UINT64_C(0x0A1171D380)` | 120 B (0xD380..0xD3F7), boot-zeroed DRAM (`BIRD_DYNAMIC_VA` at `+0x10`). |
| `BIRD_ANCHOR_MAGIC` | `UINT32_C(0x31464142)` | 'BAF1'. |

What the tasks of the camera tell each other about birds, and where the module keeps its memory. Every record has one writer. A reader copies it and looks at the count before and after; nobody waits, nobody locks.

| Writer | Record | Reader |
| :--- | :--- | :--- |
| Recognition, `z8_bird_hits` | `looks`: the hits of the finder | worker |
| Recognition, `z8_bird_window` | `asked`: AF area and frame of this request | worker, and all who read the target |
| Worker, `bird_task.c` | `wanted`: the next window of the finder | `z8_bird_window` |
| Worker | `exam`: a look of the examiner | examiner, which answers with its hits |
| Worker | `target`: the bird that is held | `z8_bird_hits`, focus, packet |
| Focus, `bird_lens.c` | `from_lens` | worker |

- `struct bird_frame`: Width and height of the picture that recognition works on: 384 x 256 px in the image areas FX and DX, 384 x 216 in 16:9, 256 x 256 in 1:1, 384 x 144 and 384 x 160 in the wide formats of NFP. All of them are cut from the middle of one field of 384 x 256 at the same scale. The rules, the networks and all records count in px of that field (`FIELD_W`, `FIELD_H`), so nothing in them depends on the image area; the hooks and the packet take off `bird_left` and `bird_top`, the focus changes over to the phase cells (`on_cells`). A frame outside 64 px to the field is not one (`bird_frame_fits`): birds are left to the stock firmware.
- `bird_of_now`: The target counts only while the camera asks for the same AF area and the same frame, and never in single-point AF. So the last bird of another area or format reaches neither the display nor the focus. A request that is just being written says nothing yet, and the bird stays. `bird_photo_area` is the area in effect, so a button that calls up a wide area out of single-point AF brings the module with it, and one that calls up single-point AF sends it away.
- `bird_fits`: Middle and size of a part inside the frame, at least 1 px.
- `struct bird_perf`: What the worker counts for `z8_nf_probe.py`, in ticks of the clock: turns, the part that copies the picture, the search for the patch, the rules, and readings of the focus. It lies first in the memory of the module, at the offsets that the probe reads.
- `bird_look_hit`: middle and size, px of 384 x 256.
- `bird_looks`: One look of the finder.
- `seq`: The count of `bird_put`. `number`: goes up by one with every look. `held`: AF-ON.
- `picture`: the picture that the hits lie in, by the count of the live view; the same by that of the recognition; that the look shows, by the count of the live view.
- `x`, `y`, `scale`: The window of this look: origin in px of the field and its size, 1/1024 of the picture. `hit`: middle and size, px of the field.
- `bird_asked`: What the camera asks a look for: AF area of the firmware, its middle and size in px of the field, and the frame.
- `bird_wanted`: The next look of the finder: middle, px of the field; share of the picture, 1/1024.
- `bird_target`: What the focus and the display go by. `kind`: no bird, the bird, or a candidate for the focus.
- `ms`: when the picture was taken in which all this lies; the bird that the display shows with these parts, or 0; when a look last showed it.
- `blur`: how far out of focus the examiner sees the bird, 1/1000 of its length; the part that decides frame and focus: BIRD_EYE_R for either eye, BIRD_HEAD or BIRD_BODY.
- `till`: ms: until then that part counts as being in its box: `sure` and as long after it as the bird needs to go a quarter of its length by what is not known of its way (`bird_lasts`), `COVERED_MS` at the most. `told`: the last look of the examiner at the bird, `clear`: the last one that showed it sharp.
- `past`: how far the bird has gone in the last 16, 32, 48 and 64 ms before that picture, as the image tracker saw it.
- `across`: how fast the bird moves by itself in the picture, widths per ms (`bird_across`); 0 while it is no more than the errors of the tracker and the pace of a bird on foot.
- `run`: start of the worker that this belongs to; 1: the bird has just been lost, no candidate yet.
- `t`: ms: last reading, last one with the bird in focus, and for how long it was.
- `of`: the held bird, and since when, ms.
- `z`: last order, um x 256 and per ms.
- `steps`: last place and focal length as the firmware has them; 1: it goes by our order; ms: since when there is no distance, or 0.
- `read`, `stock`, `goal`: the last reading as the rules had it and as the stock firmware had it, um x 256, and the last order in steps of the lens.
- `um`: the same place, um x 256.
- `focused`: 1: the bird is in focus.
- `bird_cut`: The part of the bird by which the image tracker goes: when a network saw it, and when the last picture was taken that showed it; where it was there, its way per ms, and how far the frame has gone on without it since; The way of the held bird through the last pictures, all of it seen by the image tracker, the newest last: count and time of the picture, and how far the bird has gone since the first.
- `bird_shown`: A part on the display.
- `in`: that look saw it in the frame as it stood then.
- `open`: the looks since, which have missed it.
- `saw`: those that showed it, and those that missed it while it was there.
- `lean`: how far the last ones lie off it, with their sign and without; One look of the examiner: the worker asks, the examiner's task answers. `state` says whose turn it is, and nobody else touches the rest.
- `task`: its number; 0: not made yet; below 0: there is none, and the worker does its work.
- `mem`: work memory of the second accelerator, with the look in it.
- `bird_work`: the worker's own. `pressed`: when AF-ON or the half-press last changed.
- `on`: networks in place, since which wake; starts so far; AF area; last look of the finder; AF-ON has been pressed.
- `kept`: the pictures in our planes, 0: none, and when they were taken, ms.
- `planes`: how many there are; the one with the newer picture.
- `looked`: ms: last look of the finder.
- `k`: this turn; 1: a look of the finder that the examiner has not been asked about.
- `each`: ms from one number of a picture to the next, as the live view gives them.
- `shown_of`: the bird on the display, and which of its eyes.
- `sure`: when the part that decides was last certain to be in its box, ms.
- `bird_anchor`: The worker's shared state and pictures live in one 64B-aligned cached heap block allocated on CPU 1 (`bird_ensure_mem`). A 16-byte fixed DRAM anchor at 0x0A1171D380 (strictly between C2V1 @ D340..D37F and CVT1 @ D800) holds the menu off-flag and the published cached pointer.
- `magic`: +0x00: BIRD_ANCHOR_MAGIC once mem_ptr is published.
- `off_flag`: +0x04: 0 = enabled (boot default), 1 = disabled by menu.
- `mem_ptr`: +0x08: 64B-aligned cached VA of struct bird_memory (0 until init); Single combined 64B-aligned cached heap layout: [0] : OWN_W \* OWN_H luma picture plane (221,184 B, 64B-aligned) [BIRD_HEAP_MEM_OFF] : struct bird_memory (64B-aligned) [BIRD_HEAP_PIC_OFF] : struct bird_pictures (64B-aligned) [BIRD_HEAP_STACK_OFF] : stack of the examiner's task [BIRD_HEAP_OLDER_OFF] : the picture before Without room for the last two the worker does the examiner's work itself.
- `bird_put`: Words after the first one, which counts: odd while they are written.
- `bird_inside`: The middle of a part stays in the picture.
- `bird_from_lens`: What the focus tells the worker, and all of it: `run`: the start that this belongs to, `rest`: it waits for a lost bird, `spent`: a search has ended without a find, by its number; `there`: the number of the thing that the lens has reached, `barren`: of the one at which a search found nothing; `swift`: the greatest acceleration of the bird in the picture. `cell`: the size of one phase cell in the picture, from the table of the camera.
- `changed`: What the worker tells the search: the number of the search after which the picture has changed.
- `bird_lens`: What the focus knows from reading to reading. `leads`: the order of this moment is ours, for `z8_bird_lens_place`; `ours`: the lens has taken the last one. `based`: the focal length that belongs to the place of the lens, the last one before the zoom turned.
- `bird_runs`: The worker is at it. Its beat may be younger than the time read here.
- `bird_too_small`: A hit smaller than this in its look is noise, px by class.

## Worker and examiner

`modules/bird-af/bird_task.c`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `LOOK` | `58` | Ms from one turn to the next at most, when neither a picture nor an answer comes. |
| `WAIT` | `2` | Ms: the second accelerator still works for us. |
| `IDLE` | `100` | Ms from one question to the next while there is nothing to do. |
| `NEW_PRESS` | `200` | In `bird_link.h`. Ms without a reading: AF was off in between. The time of a reading is the mean of the last 1, 2 or 4 (`0x40E047A8`), so it can step back when their number grows; that is no new press. The focus takes the next one for a new press, the worker the tier. |
| `SCENES`, `SCENES_FLYING` | `50`, `16` | Ms from one measure of the way of the scene to the next. Below the flight tier the way grows with the time while the error of one measure stays, so fewer measures of longer ways say as much. A bird that seems to set off is measured at the pace of flight (`bird_sets_off`). In flight the camera itself speeds up with the bird: at 25 ms the frame was off in 2.5 to 3 % more of the pictures on one of three birds that take off. |
| `TRIES_OF_COPY` | `3` | Newer pictures that a copy tries when the camera has taken the one it was reading. |
| `SWIFT` | `5e-5` | Widths per ms², until the lens has said how large the bird is. |

There is one kind of turn. It takes what has come (a picture, a look of the finder, an answer of the examiner), follows the bird, lets the rules judge, tells display and focus, and asks for the next look.

- `bird_ensure_mem`: One block of the heap for the pictures, the records and the stack of the examiner's task, published in the anchor.
- `begins`: Both networks are in place, and the examiner's task runs. `net_ready` says so after every wake.
- `takes_area`: The AF area; another one starts anew (`start`).
- `next_picture`: Whether this picture has had a turn yet.
- `cells_of`: The size of an area in cells. That of dynamic-area AF is what its points enclose on the display, five cells beside the centre and four above and below it at L (`0x40386C30`).
- `clocks`, `presses`, `moves`, `hears_both`, `ask_finder`, `asks`: The steps of a turn: the time and the picture; AF-ON, where a proven bird that is seen stays, whoever lets go or presses again; where the bird has gone since the last picture; what both networks say, without a bird the examiner first, for it has seen the candidates of the look before; the next look of either.
- `hits_of`: The hits of the finder as the rules want them.
- `hear`: What a network says about its last look. The bird goes back to where it was in that picture, is judged there, and goes the same way forward again. 1: the look shows the held bird.
- `turn`: One turn. `z8_bird_af_turn`: whether there is anything for one. The tier is taken from the shutter time at the press and up to `NEW_PRESS` after it, for a button may recall a shutter time with the focus; from then on it stays until the next press.

## Examiner

`modules/bird-af/bird_net.c`; `bird_engine.h` is what it needs of the second accelerator, `bird_engine.c` gives it through the Core 2 services of `ai-af`.

- `net_start`: Makes the task of the examiner on the third processor, with the priority of the worker. Without it the worker does its work, one after the other.
- `net_ready`: Both networks are in place, and the file of the examiner says how it is run and read, and which finder it belongs to (`fits`, `usable`).
- `net_ask`: Asks for a look: middle and width in shares of the picture. `bird_crop` writes it into the memory of the network, three planes of 16 bits with 128 to one step of 8 bits, in one pass from the picture of the live view.
- `net_answer`: The answer to the last look, once. Below 0: there is none, or not yet.
- `z8_bird_af_exam`: The work of the examiner's task: the look that the worker has asked for, if there is one.
- `halve`: The largest of each 2 x 2 of what a part left behind, as the input of another.
- `place_for`: The next free place for a cell, or the weakest of them once all are taken: the large bodies are read last, and the heads and eyes of a flock would leave no room for them.
- `hits_in`: The cells with something in them, the best `FOUND` of them. One plane says where something is; its largest value of a row says whether the row is read at all, and the other planes are read only at such cells.
- `worth`: What a score is worth: the tables of the stock decoder, by class and box; classes 0 and 4 both stand for a bird: 4 wins.
- `z8_bird_decode`: The hits of the examiner in px of its look, the best first; every thing once.
- `blur_of`: How far out of focus the examiner sees what lies in a box, px of its look: the disk of the lens in lengths of the bird, the mean of the coarse cells on it. 0: the network does not say.
- `examine`: The network looks. Below 0: no answer.

## Pictures, and following the bird through them

`modules/bird-af/bird_sight.c`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `DETAIL` | `.5` | How much the greys of a patch have to change from one to the next, across and down. They are whole numbers, and rounding alone, a variance of 1/12, leaves a fainter patch a fit below FIT at its own place, in any light. |
| `GRASP` | `.3` | Lengths of the bird that the patch around its head takes in at least: a head at the edge of a wing alone slides along it. |
| `FILLED` | `.7` | The share of the patch that has to lie in the box of the bird. A head at the edge of a small bird leaves more ground than bird in the patch; then it is cut from the middle of the body. |
| `SURE_REACH` | `3` | Times what is not known of the way since the patch was last found: how far it is looked for. |
| `STEP` | `.8` | The error of a step, in ways over which the piece loses its likeness (`lasts`), at `(1 - r²) / r²` 1; a better likeness has less, by its root. On 721 heads of 22 clips that way is 2.9 samples in the weaker direction, 1 to 7 from bird to bird. A wing edge or a stripe is alike all along itself: there the way is long, and a place on it says little. |
| `MOSTLY` | `1` | `(1 - r²) / r²` of a step above which the bird has changed its look: more of the grey differs than agrees. |
| `DENSE`, `THINNEST` | `3`, `16` | Px of the live view across one sample: up to the first all of them are read, above it 4 x 4 spread over the sample (`thin`), up to the second, so that four samples lie in one load of 64 px. |
| `PITCH_LESS`, `PITCH_MORE` | `.7`, `1.5` | Between these the fineness of the crops stays. |

- `rooms`: What the flight tier keeps in place of older copies of the picture: `BIRD_CROPS` 8 pieces of `CROP` 96 x 96 samples round the head, one for each picture.
- `gripped`: The most exact part that is known, the eye, else the head, else the body, where the course has it in this picture. Never the middle of the body in place of a head: the way counts for the head.
- `pitch_of`: Px of the live view from one sample to the next, so that the head fills `PATCH`. It changes only when the head is another size for sure, because pieces of two finenesses do not compare.
- `errs_by`: The error of a find. One of likeness r is entirely wrong with a chance of (1 - r²)² and lies then anywhere in the disc that was searched, half the square of its radius away; else it errs by `STEP`. The law holds for 17436 finds on 721 heads of 22 clips, searched 8, 16 and 30 samples around: at likenesses from .95 down to .5 they are 8.0, 9.3, 11.2 and 16.9 samples off where it says 7.6, 10.1, 12.2 and 14.7. `own`: without the error of the piece, which every place of the chain shares.
- `finds`: One witness: the place of a piece in this picture, looked for as far as the bird can have gone since, and its error, that of the find on top of that of the piece. `together`: the surer of two witnesses, less sure by what they contradict each other.
- `next_piece`: The piece round the head in this picture, for the steps after it. The chain has room for three (`of`): the first, the last, and the one that is cut. `no_pieces`: there is none.
- `measures`: One step of the chain: the last piece and the first one, together. The chain stands between the place that the course foretells and the find, by the errors of both: a wing that is half alike does not carry the frame up at a take-off. The course gets the find itself. Not found: the bird goes on by its course, and the chain gets the error of that. `fine`: what the step itself errs by.
- `runs_on`: The crop of the new picture and its step. `runs_again`: the chain from the picture that a network has just answered for up to the newest; one in between is measured once the head can have gone farther than a step errs. `lets_go`: patch and chain end.

- `room_of`: The place of one of our pictures. `plane`: that of the one with these greys.
- `watches`: After a search without a find: whether the picture around the point is still the one in which it ended.
- `view`: the picture on the display: its count, its size, when it was taken, and our copy of its grey, 0: there is none; px of the copy, and rows that are copied at once.
- `look_up`: The newest picture, with its number and the time at which it was complete.
- `bird_take` (`bird_picture.c`): A crop out of the picture on the display. The picture is held while it is read, and its lines leave the cache first, since the camera writes them past it.
- `reads`: The area `need` of this picture lies in our memory, copied by `bird_copy` unless an area that holds it was copied before. The camera leaves a picture alone for a short time only, so every step copies just what it reads, and a newer picture ends the copy. `every`: 1, or so many rows of the picture lie between two that are copied.
- `bird_field_of` (`bird_picture.c`): Where the field of 384 x 256 lies in the live view. The frame fills the live view across or down, and the field around it can reach beyond its edge; a look that does so gets the pixels of the edge.
- `keeps`: Takes the area along, in place of the oldest picture that we have (`extent`): the surroundings of the thing that the examiner is asked about, for its answer lies in that picture.
- `taken_at`: When the picture of this number was taken; one that we do not have is reckoned by `each`. `kept_at`: One of our pictures.
- `cut_out`: The image tracker takes the part that a network has just seen, the eye, else the head, else the body. Never what it has followed itself: once it has slid to the ground it would keep to that. A patch without detail, or with stripes alone, fits everywhere along them. `by`: from where the rules have the bird to where it is in this picture.
- `pan`: How far the camera has turned since the picture before, while a bird is held or a candidate is known.
- `follow`: How far the frame has to go for this picture. A bird that is not found, behind a twig or because it has turned, flies on: for a moment the frame does too, by its speed from the time at which its path ends. Only the surroundings are read in which the bird can be (`reads_round`).
- `went`: The bird has gone `way` since the last picture: written down with the time of this one, whether it was followed or went by its speed.
- `since`: The way of the bird since `then`, as far back as it was followed: `when` is the count of the pictures or their time.
- `goes_again`: Without such a picture: the path after the look anew, by the speed that the look has taught.
- `catch_up`: A network has seen the bird in an older picture, and nothing has followed it since: it has just taken the lock, or was out of sight. The piece comes from our picture nearest to that one, no farther than `LASTS` ms away, where the bird was then, and is followed through the later ones into the newest (`catches_up`). A piece of the new picture at the old place would hold the ground that the bird has left. 0: not found, and the next turn looks for the same piece again.

## The picked subject in 3D-tracking

`modules/bird-af/bird_mark.c`

3D-tracking follows what the AF point lies on when AF-ON is pressed, recognized or not. The picture is a third witness beside the two networks: it knows the subject by two looks at it, the first one, which stays as the anchor, and one that is learned anew.

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `POINT` | `PATCH / OWN_PX`, .042 | Width of the marked patch, as a part of the picture: a piece at its finest, about the size of the AF point on the display. |
| `TILE` | `2.5 * PATCH` | Way from one tile of the search to the next. A crop is 4 pieces wide and holds places up to 1.5 of them from its middle, so neighbours overlap by half a piece. |
| `TILES` | `3` | Tiles for one picture while the mark is lost: what fits in a turn of the worker. The next picture goes on where this one ended. |
| `BOTH_SAY` | `3` | `(1 - r²) / r²` up to which a place counts that both looks name by themselves: a half of the likeness is gone, and two pieces cut at different times do not err to the same place by chance. |
| `AT_REST` | `2` | Samples around the place on the ground in which a thing that sits is looked for: the turn of the camera is known to a part of one, and a head that turns moves by one or two. |
| `CLEARER` | `2` | Times that another place has to be more alike before a thing that sat has left its place. |
| `SETTLES` | `.3` | Part of the difference by which one look draws the place on the ground. It takes away what the turn has added up over some looks, and leaves what one look alone errs by. |

- `points`: A press on something that nothing recognized lies under marks it, when it has detail (`DETAIL`). Plain sky or water is no subject; there the point waits for something.
- `recognises`: Where the subject is in this picture. One that sat stays where it was on the ground: its way is the turn of the camera, which is measured from the whole picture, and only a place that is clearly more alike says that it has left. Along the edge of a wing every place looks alike, and a chain of looks would slide there with every shake of the hand. One that has left is looked for where its course has it, and beyond that in a spiral of tiles outwards from the place it should have reached, never outside the picture. A far tile counts only when both looks say it. Not found: the frame goes, the lens rests, the search goes on. Another subject is never taken by itself; AF-ON again picks anew.
- `mark_seen`: A crop for this search, in the fineness of the mark, with the colour in its grey. `mark_at`: the expected place. `next_to`: the next tile of the spiral.
- `resembles`, `known_as`: Both looks at a place, together and one by one.
- `cut_anew`: The first look, cut from this picture. `marks`: one look.
- `remembers`: A new subject gets its first look and its colour. The same one gets a new anchor only where the picture itself has it at another size, or where the networks have proven it while the picture has not known it for `COVERED_MS`. The learned look is renewed as often, and only from a place that is sure.

`modules/bird-af/bird_picture.c`

- `pairs_of`: The colour of the crop, half as fine as its grey, taken under the same lock.
- `bird_colours`: The direction in which the colour of the subject parts from what lies round it, by the means of both and how far each scatters (Fisher 1936), with the sign of the difference in grey. `TINT`, `TINT_BITS`: its weight, as much as the grey of a clear difference, in 1/32.
- `tinted`: Adds that to the grey, so one comparison sees grey and colour: a blue bird before leaves of the same brightness stands out.

## What the display and the focus are told

`modules/bird-af/bird_show.c`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `CALM_MS` | `200.0` | The frame. The image tracker carries every part from picture to picture; the looks of the networks say where it is, and scatter; the looks of so many ms count together. Shorter than a bird holds its head still between two turns (0.3 s and more, an estimate), longer than two looks (0.1 s on the camera), else there is no mean. |

- `box_of`: A part on the display as a box of the picture. `tell_parts`: the parts for the display. `tries`: the candidate for the focus, and none while it waits for a lost bird.
- `draw`: A part moves towards where a look has just seen it, and hands back by how much, px. What the look counts follows from the last looks themselves (Trigg and Leach 1967): as long as they lie on all sides of the frame they scatter, and each counts little; once they lie on one side the frame is off, and they count in full. So the scatter is that of this part of this bird, whatever its size, the lens and the light. It is known from the looks before this one: a single look elsewhere counts as scatter, the next one there brings the frame over. The first looks at a part count as a mean. Where the image tracker has not followed the bird nothing speaks for the frame: the nearer the look comes to half of the part, the more it counts, and from there on the frame is not on the part and it counts in full.
- `q`: What the last looks have shown of each part. No frame where nothing is seen; the focus waits for a bird that was just lost.
- `gone`: A look shows the bird and not its head. Has something covered the head for good, or has the look missed it? How often looks miss it on this bird is known, and so is how likely the bird has turned it away since it was seen last. Misses come in runs, behind a wing or in a blur, so the second one says less than is reckoned here; and a head that is given up by mistake moves frame and lens there and back. So 1 only when a turn is ten times as likely as a miss, an estimate. A head that is seen in two looks of three or more could go after 0.15 to 0.2 s, and stays until nothing can cover it any longer, COVERED_MS; one that is seen in every other goes after 0.3 s; one that is seen in every third, on a small bird far away, after 0.4 s.
- `decides`: The part that decides frame and focus: the eye, else the head, else the body.
- `sure`: When the part that decides was last in its box for certain, ms: a look has just shown it there, or the image tracker has found it again since and no look has missed it, nor the head that carries it. An eye is as sure as its head: the frame on the head is there when the eye is shut or turned away. A box that lags behind the bird does not count.
- `steady`: What the display and the focus get. Every part goes along with the bird, and the looks that see it draw it to its place. p: what the last look of this turn that saw the bird has shown, or 0. Whether the bird has turned its head, and whether it shows an eye, is for find_head() to say. A look that shows no head, behind a wing or a twig, says nothing about the eye: that stays with the head for as long as something can cover it, and so does the focus, but nobody calls it in focus; the two networks do not always agree which eye it is. The eye goes where the head goes, and is on while it lies in the head. The head is on while its box touches that of the body: a bird that sits upright carries it above its body.
- `remember`: The distances that come in now were read some pictures ago: where the bird was then.
- `tell`: What the focus and the display go by until the next turn.

## Focus: the cells of a reading

`modules/bird-af/bird_cells.c`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `MAPS_AT` | `0xA037D9710u` | Pointers to the maps of the reading: the mean of the camera for each cell of 256 px, its rank, where it comes from, and the entries of its two sources; then every column as it was read, with rank and entry. |

- `z8_bird_reading`: One cell of the reading: its distance without its own zero, its rank, and the entry with its lines, where it is one of the first table (`lined`). The fine cell counts; where it says nothing, the mean of the camera for its column takes its place, with the entry that it came from.
- `lines_of`: The four lines of a cell, one below the other, as the camera read them before it made one distance of them (`0x40DF9EF8`): each has a phase from two curves, an error and a rank. The mean of the four phases gives the distance of the camera to the last bit; what the camera does with it afterwards, for the f-number and the size of the sensor, is taken over as the slope that it has there. Only the first table of the camera holds them. The four are reckoned side by side (`distances`, `errors`), with what all cells of the reading share (`struct frame`) and what is the same for the lines of one cell (`struct scale`).
- `z8_bird_cells`: All cells of the reading, `zero` added, and their lines; 0: the maps or the grid are not there.
- `z8_bird_grid`: Where the cells of this reading lie: the first column, their width and the strip.

## Focus: from the reading to the order

`modules/bird-af/bird_lens.c`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `WAITS` | `{ 500, 700, 1000, 1400, 2000 }` | Ms, a3 at 1 to 5, for a held bird. The stock firmware waits 200, 300, 500, 700 and 1000 ms, and 1000 ms at every step while a subject is recognized: so 1000 at 3 and its ratios around it, 500 at least, for which a bird that nobody sees is held. |
| `RECORDS`, `RECORD_PLACE` | `1000`, `2` | The camera writes the place of the lens once a millisecond into a ring of records of 42 bytes: 0x55, a count, then the place in steps, not aligned; all 42 add up to 0. `LENS_NEWEST` hands out the newest one, `LENS_RECORD_OF` the one so many ms older, or 0 when its sum is wrong. |
| `RECORDS_TRIED` | `3` | In 482 s of recordings one record in 260 is damaged. The one before stands for it, two back at most, as in the firmware (`stood_at`). Without any the lens is taken to be nowhere: no green, no order is timed. |
| `RESTS`, `RESTS_EACH` | `100`, `10` | An order is timed when the lens has rested for so many ms, looked at every 10. |
| `MOVED` | `2` | Steps: a lens that differs by less stands. |
| `RESTS` | `100` | Ms that lens and orders have stood before an order is timed, longer than any motor needs to begin: else the answer to an earlier order is taken for that to this one. |
| `ANSWERS` | `17` | Ms from an order to the first step of the lens, until it has been timed in this press (`times`). |
| `ZOOMED` | `200` | The way of the lens from end to end has changed by a part of so many: another focal length. The focal length alone does not tell, for it changes with the focus as well. |
| `LEAPS` | `30` | M/s², 3 g: no bird turns harder. |
| `PANS` | `2` | Rad/s²: how hard a photographer swings the camera. |
| `FLIES` | `30` | M/s, or mm per ms: no bird flies away faster. |
| `ANYWHERE` | `1e12` | No limit to where the bird can be. |
| `WAITS_SINCE` | `0x2C` | When the stock focus began to wait before it searches. |
| `DISTANCE_KNOWN` | `0x1C` | In the state of the lens: 0: the distance counts as confirmed. It is set for the one call and put back. |
| `SPEED` | `0xB04` | In the state of the lens: by it the original chooses its formula. From 1.25 mm/s on that takes the speed from two whole steps 30 ms apart. Ours has no curve in it, so it is 0 for the one call and put back, and the speed arrives as it was sent. |
| `DRIVE` | `0x10` | In what the stock firmware orders: 2 to 6 are the steps of a search, and none of them is in focus. |

- `step`: One reading: `looks`, `begins`, `meets`, `reads`, `expects`, `searches`, `follows`, `judges`, `tells_turns`, `moves`, in this order. `struct step` holds what all of them know about this reading.
- `looks`: Where the lens is, in steps and in um x 256; more steps lie towards the camera, more um away from it. `turns`: the ring of the zoom turns, until the focal length rests for longer than it did between its last two changes.
- `times`, `asks`: How long the lens takes from an order to its first step, from the record that the camera keeps of its place every ms. Only an order after a rest is timed. The mean holds for the press; no lens is learned.
- `boxes`: Where the bird was on the cells when a reading was made. Around a marked patch the cells are read in an area three times its size: it is smaller than a cell, and a twig may lie on it.
- `begins`: A new press starts anew. `back`: the press is on the bird that the focus had a moment ago, on a lens that tells its ends: the lens goes to where that was, and the filter goes on from there, so one stray reading does not take the lens elsewhere. `rest`: the bird has just been lost, and the focus waits. Both hold for as long as a3 says, and only for a bird whose distance is known.
- `zooms`: The zoom turns while AF is held: the bird, its distance and its speed stay, taken over to the new focal length. The lens tells infinity only up to the way it can go beyond, so the distance is as unsure as the zoom has moved it, and the next reading decides.
- `gone_since`: How far the bird has gone since `ms`: the distances that come in now were read some pictures ago.
- `reads`: The distance that counts: of the bird, of the point, of the dynamic area, or that of the stock firmware.
- `meets`: The bird, the candidate or the place is another one than with the last reading: the filter, and what was right, start anew before that reading counts.
- `expects`: The nearest and the farthest place that the bird can have reached since a reading last fitted it, and how it is followed (`struct bird_manner`): a3 in the table of the module for a bird, in the table of the camera for a dynamic area.
- `searches`: What a miss means for the search. While it searches a reading counts only when others agree. `blind`: nothing was read where the lens should be able to read it, so it is somewhere else. A point whose next strip reads nothing either stays blind; one that is on its way back to the bird does not search. `unread`: no reading yet since the press.
- `follows`: The filter, or the search in its place. `came`: when the lens got to the distance of the bird; `known`: a look since then has shown it sharp there (`clear` of the target), and nothing has changed the distance; `had`: the last reading of it, or the last look that shows it sharp where the lens stands. A look alone does not say that a large bird is no farther: a heron 5 m behind the reeds is blurred by a fortieth of its length.
- `judges`: In focus or not; `there`: the lens has reached the thing; `kept`: it was sharp in this press, and another distance waits by a3 before it takes the lens, from a candidate too.
- `tells_turns`: What the worker hears from the focus: `struct bird_from_lens`, the only way back.
- `yields`: Whose the lens is after a search without a find, while no bird is held, tried or waited for. `TO_CONTRAST`: the lens is back where the search began and has been told to stay; from the next reading on everything is left to the camera, and its latch is closed (`KEEPS_TO_CONTRAST`), so contrast AF, which reads what the cells cannot, begins at once. `FOUND`: the lens has come to rest (`HAS_RESTED`) and the camera calls it sharp (`CAMERA_SAYS`: the last answer that it gave out, 2 sharp, 1 failed); the lens is left there. `HAD_ITS_TURN`: it rests and is not sharp, or the camera has locked before in this press and gives contrast AF no second turn (`HAS_LOCKED`); the module has the lens again and takes it back. A new press, a bird, or readings that agree end all three, and the next search begins from the place at which the lens then stands. In the last two the worker watches the picture for a change, which starts a new search; not while contrast AF moves the lens, for then the picture changes by itself.
- `rests_at`: Rest is measured from the place where it began, so a slow scan is no rest.
- `HAS_RESTED` 500 ms: longer than contrast AF needs to begin, five readings at 30 a second and two pictures, and than it rests between two ways: 67 ms with the 500 PF, in the recordings of testers.
- `moves`: The nearest step to the place, inside the ends of the lens and the limiter. `DRIVES`: our order. `HOLDS`: nothing is known and the lens is where it should be, so it stays. `LEAVES`: the stock firmware focuses. The order lies as far ahead as the bird goes until the lens answers.
- `um_of`, `steps_of`: Ways of the lens in um and in steps, the second as the stock firmware reckons them.
- `shift_of`: The zero of the exposure, um x 256: where the phase cells read a sharp picture at this aperture. The stock firmware adds it, and the fine tuning at `TRIM`, to the phase of a cell (0x40E15E58).
- `magnifies`: How large a thing that comes into focus at `x` is on the sensor against its size: the way of the lens from there to its far end over the focal length. A lens on the FTZ says no ends (`ENDLESS`); there the way to the far end follows from the distance that it reports, as the square of the focal length over it. Unknown when it reports none, or one whose way to infinity is less than a depth of focus: that is the last mark of the lens, not a distance.
- `tells_focus`: What the lens says to the rules: its f-number, the magnification of what is at `x`, and the size of a step.
- `cell`: Size of a phase cell in the picture and the middle of the middle one, from the table of the camera, which knows DX and the crops. `swift_of`: the greatest acceleration of a bird at `x` in the picture, widths per ms². `width`: of the picture on the sensor, m, smaller in DX.
- `reach_of`: The place that a bird at `x` can have reached at most in `ms`, going away (`way` 1) or coming (-1): at the magnification m it is f / m away.
- `stays`: The bird keeps its place in the picture and its distance. Whatever the shutter time, a bird that sits is focused as one that sits.
- `sees`: A new look: where the lens stood when its picture was taken, from the ring of the lens, how far from there the bird can be by what it says of the blur (`within`), and `whole`, the defocus that blurs the bird by its own length.
- `allows`: Where the bird can be, for the cells: within `within` of the place of the last look and as far beyond as it can have flown since, and for a bird that stays also by its other looks. A distance outside is given up for the place where the bird looked sharpest. A search ends once the looks leave no more than the cells can read from one place, and goes back to that place when it finds nothing. For a marked thing that stays there is no look; there only layers count that hang together with its last distance (`bird_keeps` in `rules/bird_focus.c`), until a3 has run out: what else lies in the area three times the mark is not it.
- `narrows`: The ends of the way for a search: those of the lens, or for a held bird the part of it in which the looks say that it can be (`can`). Beyond it no reading is taken for the bird. Not once the cells can read all of it from one place (`bird_finds_in`): then the search is over anyway. `set`: both ends are places, by the lens or by the looks, so a search can begin towards the nearer one; `known` says it of the ends of the lens alone.
- `waits`: Below the shutter time of flight the lens waits by a3 at the distance of the bird before it searches: for something that covers a bird that was sharp. One whose last look was blurred is not covered but out of focus, and the search begins at once.
- `limits_of`: The ends of the way of the lens, steps, with what the limiter leaves of it: as 0x40E0F0D8 cuts the order for a Z lens, by `limits_by_metres` for one on the FTZ.
- `limits_by_metres`: Where the lens stands at the limits in metres, for a lens on the FTZ. Such a lens reports its distance in coarse codes and its place with a zero that drifts between two presses, so the place of a limit is found anew for each press: a reading gives it with the error of its code, the edge between two codes (`crossed`), at the mean of their dioptres, with half the way moved in between, and the edge with the smallest error stays. A limit far from the reading has in addition the error of the scale, its way times the magnification at the limit. The lens may go so far beyond the place as it may be wrong: never short of the limit that was set. With a bird beyond it the lens of the recording went 2.5 % past a near limit of 23.7 m and 3.4 % past a far one of 11.9 m.
- `METRES_OLD` 8 ms: the age of the distance in the state of the camera, by the steps at which its codes change in a recording of the AF-S 500 f/5.6E PF. `METRES_READ` 1.0292: half a code, codes standing 2^(1/12) apart. `METRES_MOST` 76 m: the last code, which means everything beyond too.
- `struct bird_limit`: a limit of this press: the distance that was set, the error, the place, and whether an edge gave it.
- `moves` holds the place at which the order arrives, its speed included, inside these ends; an order beyond them becomes the end itself, without a speed.
- `lock_on`, `stock_waits`: a3 as it is set, and what the camera waits at that step.
- `on_cells`: The box as it lies on the 29 x 17 cells of the full sensor: the rules know those, and a smaller part of the sensor has its own. The table of the camera gives the places of the cells in units of the frame, so `cell` and `width` take the frame along.
- `leads`: Our order for the one call of the stock routine 0x40E0F660, which takes one when the byte at `ORDER` is set.
- `goes_out`: What the stock routine made of the order. It keeps the lens where AF-S has locked it, where the hand turns the ring and where the camera is in manual focus; then the order is not ours, and its answer is not timed.
- `holds`: The lens stays: the order says `STAYS`, and no place is kept (`NO_PLACE`), from which the stock firmware would go on between two readings.
- `copies`: Between two readings the stock firmware orders anew from the copy that stands behind each record.
- `call_focused`: In focus or not, in place of the answer of 0x40E11A50, which asks only whether the lens stands where the reading is.
- `z8_bird_lens_place`: The place of an order, in steps x 256, as a whole step. The original cuts it towards zero, half a step short on the mean; while the module leads the nearest step counts, with the part of a step that its goal has. In place of the call at `0x40E0F8F4`.
- `z8_bird_lens_leads`, `z8_bird_lens_kind` (`bird_lens_kind.S`, `0x40E0F05C`): While the module leads, a lens on the FTZ that is ahead of its goal is slowed as a Z lens is. The original stops it.
- `leads_focus`: The module runs, and the AF area is one in which it focuses.
- `z8_bird_way_of_focus` (`0x40DB13F4`): Who moves the lens after this reading, in place of the call of `WAY_OF_FOCUS`: nobody 0, phase detection 1 (`BY_PHASE`), contrast AF 2 (`BY_CONTRAST`). It decides by the class of the reading (`READING_SAYS`: 1 in focus, 2 out of focus, 3 and 4 unreadable) and by how many of a class came in a row; three to five unreadable ones give the lens to contrast AF, and a latch keeps it there for the press. While the module leads the class is out of focus, for `MISSES_ENOUGH` 4 readings (`MISSES_IN_ROW`; the camera asks for 2 to 4 before it moves the lens), so the first order leaves with the first reading, and where the answer is contrast AF all the same the latch is opened (`KEEPS_TO_CONTRAST`) and phase detection goes on. The latch is opened before and after the camera is asked, since it closes it by its own clock as well, and a scan that is under way when a bird comes is asked as following (`STAGE_SCANS`, `STAGE_FOLLOWS`). The camera decides alone while the lens is left to it (`yields`), for the fine step by contrast that AF-S adds after its lock (`ADDS_CONTRAST`), and without phase detection (`phase_there`: the round has none, `PHASE_THERE`, or the camera is set to contrast alone, `FOCUS_BY`).
- `z8_bird_subject_comes` (`0x40E2B520`): The focus of the camera waits up to 7 ms in every reading for the subject of its own recognition. While the module leads with a bird of its own nothing waits for it.
- `z8_bird_by_metres` (`0x41083284`, `0x410835D4`), `z8_bird_ends` (`0x40DBF7EC`, `0x40DC042C`), `z8_bird_stands` (`0x40DC01A0`, `0x40DC05D0`): What the stock limiter page asks about the lens: steps for a distance and back, both ends, and where the lens stands. While the limiter is ours (`limits` of the anchor) the answers are in millionths of a dioptre (`PER_DIOPTRE`), 0 at infinity, without an end. The page leaves out every distance beyond the ends, and the stock routine for them (`0x40DF11F4`) knows Z lenses only: for a lens on the FTZ it says 0 for both, so the page began wherever the count of the lens had its 0. The steps are kept with the limits; the focus goes by the distances.

## Places in the stock firmware

`modules/bird-af/bird_hooks.c`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `OF_PART` | `{ 0, 1, 3, 2 }` | Line of NAMES for body, head, right and left eye. |
| `RESULT` | `0x2D0` | Number of the picture that the finder looked at, by the count of the live view; `z8_l0_tap_seq_of` makes the count of the tap from it. |

Calls of the stock firmware go through the module, each at the one place where its work changes hands. The stock routine always runs too; while the module is off or has nothing to say, nothing around it is touched. The hooks use whole numbers only.

| Place | Handler | What changes hands |
| :--- | :--- | :--- |
| `0x40FE9E8C` | `z8_bird_hits` | the hits of the finder reach the track manager |
| `0x4103C954` | `z8_bird_window` | the window of the next look is made |
| `0x40E1A774` | `z8_bird_cells_wanted` | the camera chooses the phase cells that it computes: those around the bird |
| `0x40E11440` | `z8_bird_lens` | a distance has become an order to the lens, and is about to be called in focus or not |
| `0x40E0F8F4` | `z8_bird_lens_place` | the place of an order becomes a whole step |
| `0x40E0F05C` | `z8_bird_lens_kind` | the kind of the lens decides how it is slowed near its goal |
| `0x40DB13F4` | `z8_bird_way_of_focus` | phase detection or contrast AF moves the lens after this reading |
| `0x40E2B520` | `z8_bird_subject_comes` | the focus waits for the subject of the camera's own recognition |

- `NAMES`: Where the firmware keeps the six classes of the network.
- `frame_of`: The frame that recognition works on, from the descriptor of its picture.
- `take`: Takes the hits of this look for the rules. The stock firmware comes by with every picture, twice for one look while AF runs: what lies there the second time is what `hand_on` has left.
- `hand_on`: The track manager gets the one bird that the rules hold, led by that time, and nothing else.
- `side`: One side of the window: `n` px of the look, `size` px of the frame, `of` px of the source. Gives where it begins in the source, and how many px of the look it fills.

## Frame

`modules/bird-af/bird_packet.c`

- `z8_bird_af_shown`: the target holds a bird that is in sight, for the report from dynamic-area AF.
- `z8_bird_af_packet`: The stock firmware makes its own subject out of the parts that bird_hits hands it, some looks late. Here it gets the places of now.
- `at`: an animal has its body where people have the head.

`modules/bird-af/bird_screen.c`

- `z8_bird_af_pictured`, `seen_at`: The camera counts the time of a picture in us from its start; `behind` is what lies between that and the clock of the module.
- `z8_bird_draws` (`0x4103D040`, `0x4103D0A8`): The display is about to draw a picture with its frame. The frame gets the place at which the bird was in that picture (`bird_was_at`), in the size that the camera gives to what is recognized. Without a bird it is left empty.
- `bird_scale`: Two points of the frame and where the camera puts them in the photo (`photo_of`), a quarter of the frame from its edges, where the camera does not cut them. All other places follow from the two.
- `z8_bird_photo_frame` (`0x40F2E934`): The frame that a photo carries for playback, by the time of its exposure. Only while the way of the bird reaches back that far (`BIRD_PAST` steps of `BIRD_PAST_MS`).

## Rates

`modules/bird-af/bird_rates.c`, `modules/bird-af/bird_areas.S`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `PICTURE_120` | `6906` | Thousandths of a stop: the shutter time of 1/120 s, one picture of the live view in C120. |
| `MOST_STEPS` | `0x400` | The camera gives the shutter time in stops, as a fraction. One with a larger divisor is none. |
| `TO_BEGIN` | `1000` | Us before the next picture in which no cells are handed on any more, so that they never meet those of the next one. |
| `PERIOD_120` | `8333` | Us from picture to picture at 120 a second, for as long as the camera has not said its rate. |
| `WAITING_PARTS` | `4` | The most parts of the cells of a picture that are written down. |

- `z8_bird_rate` (`0x40F2AD40`): The rate of the live view and of the focus readings, as the number of steps that it lies below 120 a second (0: 120, 2: 60, 4: 30). 120 with the switch on, as in C120, in photo mode with a shutter time that fits one (`fits_a_picture`), outside a burst and while the camera saves no power.
- `z8_bird_resting_rate` (`0x40F2987C`): At rest the camera shows 30 pictures a second on the monitor and 60 in the finder. While the module leads it is 60 on both: the finder network sees a bird twice as often before the first half-press.
- `z8_bird_ftz_rate`, `z8_bird_lens_orders` (`0x40DEDC54`): For a lens on the FTZ the camera drops an order that comes within 14 ms of one of the same type, so of 120 a second half get through. While the module runs and the switch is on, such a lens takes a changed goal at once, as a Z lens does.
- `z8_bird_cells_read` (`0x40DABAA0`): The cells of a picture have come. While those of the last one are at work the camera drops them; here their places are written down.
- `begin_waiting`, `z8_bird_next_frame` (`0x40E2B3E8`): What was written down goes in as soon as the way is free, before the camera waits for the next picture, unless a newer picture is about to begin or a record still needs the subject of the camera (`needs_no_subject`). With the switch off nothing is kept, and no lock is taken.
- `z8_bird_next_row`, `z8_bird_next_buffer`, `z8_bird_buffer` (`0x40DAEF7C`, `0x40DAEF80`, `0x40E18B8C`): Which of its two buffers the camera has the cells of a picture in. A picture that is handed on late is read from its own.

Above `cv_mode` `0x212`, in video and in C15, C30, C60 and C120, the camera has its second accelerator off, for it looks for no animals and vehicles there. `c2v_want_keep_on` in `z8_faceprio_hook.c` keeps it on in those photo modes while birds are wanted (`birds`), under the same guards as in video, and has the camera decide again when the wish changes.

## The settings of the module

`modules/bird-af/bird_options.c`, `modules/bird-af/bird_areas.S`, `modules/bird-af/bird_menu.c`

`struct z8_bird_options` (`core/include/z8_bird_af.h`) lies in `AFOPT0/1.CFG`, `more` and `mode` behind the 64 bytes that older firmware knows (`ext_af_cfg_read`); `ext_cfg.c` loads and saves it and hands every change to `z8_bird_af_options`. The copy in the anchor is what the module goes by. `z8_bird_af_tick` puts it into effect, on the worker of CPU 2.

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `VR_MODE` | `0x0700067B` | The VR mode of the camera for photos: 0 off, 1 Normal, 2 Sport. |
| `VR_STAYS` | `300` | Ms without a photo and with the same tier before the VR mode changes. A dial that is turned across the limit, a button let go between two bursts and a metering that wavers there take their time from the hand and the light, not from lens or aperture. |
| `F_LENS` | `0xFFFF` | The number of a lens on the FTZ that tells none. No lens has it. |
| `FTZ` | `3` | The kind of mount at `LENS_MOUNT` for a lens on the FTZ. |
| `STYLE_TRUE_SIZE` | `0x11` | The style with which the display draws a frame in the size that it is given. |

- `bird_flight_speed`: Whether the shutter time that the camera is about to use has reached the one that the photographer has chosen, thirds of a stop from 1/500 s, or always, or never. Never with Time or Bulb (`open_by_hand`): the time that is set there counts for nothing. No other place holds a limit.
- `bird_allowed`, `bird_switch`: The module is switched on and no `SAFE.FLAG` lies on the card; a switch of the page is on. Three of them are off as the module comes (`Z8_BIRD_OFF_AT_FIRST`): the limiter, 120 on the screen, and single-point AF, which a build with SPAF has off for good.
- `obey_areas`: Whether the camera recognizes subjects in dynamic-area and single-point AF. It works that out once, from the settings, and keeps the answer until one of them changes; so it hears of every change of ours as of one of the subject setting. `areas` in the anchor: 1 while the module leads, and the bit of each of the two areas whose switch is on (2 single-point, 4 dynamic-area), else 0, and then every place in `bird_areas.S` gives the stock result.
- `z8_bird_areas_…`: One for each list of areas with a kind of subject, named by its place; the list is a word with a bit for each area, and gets those of dynamic-area and single-point AF, at three places that of dynamic-area AF alone.
- `z8_bird_report_dynamic` (jump table at `0xA029EB920`): the focus task reports the bird from dynamic-area AF as from the areas with a subject.
- `z8_bird_shown_dynamic`, `z8_bird_frame_dynamic`, `z8_bird_frame_size` (`0x40F2CB34`, `0x40380470`, `0x40387848`): The live view shows the points and the frame of the bird together, and the frame has the size of what is recognized.
- `z8_bird_focus_area`, `z8_bird_shown_single`, `z8_bird_frame_single` (`0x40E0DD60`, `0x40F2CB70`, jump table at `0x42AC0410`): With its switch on, single-point AF is focused as the smallest custom area, and the display shows its point and the frame of the bird together. Left out of a build with SPAF, which has its own code there.
- `limits`, `z8_bird_limiter_there` (`0x4044C60C`, `0x40F3EDAC`, `0x40FD1218`): The camera has a focus limiter for this lens: its own answer, or ours for a lens on the FTZ.
- `obey_limits`: Hands the switch, and the distances of the stock settings `0x7B01` and `0x7B02`, to the focus.
- `own_limits`, `z8_bird_limits_lens` (`0x40FD1228`): The camera keeps the number of the lens with its limits (`0x7B00`, 16 bits), and at mounting `0x40FD11EC` puts the set of another number aside. An F lens can have the number 0, and a set with 0 is taken for none: it would stay, and its steps would hold for the next Z lens. So a lens on the FTZ gets the number that it reports itself, else that of the setting `0x04002D18`, else `F_LENS` 65535, which no lens has; a set without a number gets it as soon as it is saved, and a set of another lens is put aside whenever it is found. Only the distances of a set with this number count.
- `vr_wanted`: The mode of the tier that the shutter time picks, when the camera offers it for the lens, else that of the camera.
- `obey_vr`: Puts it in effect when no photo has been taken and nothing else was wanted for `VR_STAYS`, and has the camera work out what follows from the setting. Every exposure takes the mode in effect with it, so a change in a burst would start the VR anew between two photos.
- `z8_bird_vr` (`0x40F39FE8`): The camera reads the setting for the mode in effect (rule `0x40EF4DB4`, result `0x217B`).
- `z8_bird_vr_of_photo` (`0x40F7B164`): For a photo it sends the setting itself to the lens once more (`0x40F7B124`), so the mode of the tier has to stand there too. In video that place reads another setting.
- `z8_bird_exposes` (`0x40F6CEEC`): when the last photo was exposed, whoever released it.
- `reads_keys`: The function of each button in the bank in use. A button that has a stock function by now has none of ours.
- `takes`: A button with a function of ours is taken out of the reading for as long as it is pressed, so the camera does nothing with it. The function counts once, when it goes down on the shooting screen (`shooting`). `body`, `lens`: the buttons that are pressed (`down`), and that were taken (`taken`), a bit for each; the camera reads the two groups apart.
- `pressed`: What a button does: turns the switch (`switches`), asks for C120, or takes `Flight from` from the chosen time to always, never and back. The chosen time stays in the low six bits.
- `z8_bird_menu_title`, `_value`, `_help`, `_switch`, `_press`: The page: name, value and help of a row, whether it is a switch and how it stands, and what `OK` does to it. `z8_bird_key_text`: title and help of each function in `f2`. `z8_bird_key_there`: whether this build has a function; one that it lacks is not listed, and a button that the card gives it does nothing. The rows of the functions in `f2` (`.bird_f2`) lie in the feature zone too: the bank of that page has no room for them.

## The button C120

`modules/bird-af/bird_modes.c`

| Name | Value | Meaning and source |
| :--- | :--- | :--- |
| `ASKS_FOR` | `1000` | Ms that a press waits while the camera itself lets no button act or has its C modes greyed out. After that nobody expects its effect any more. |
| `MODE_LANDS` | `1000` | Ms in which the capture takes over a new release mode at the most; it takes a few. |
| `C_MODES_CLOSED`, `PIXEL_SHIFT` | `0x070006A5`, `0x06006200` | Settings that grey out the C modes. |
| `LINE_RESTS` | `100` | Ms in which an edge that is on its way through the stock line has to be done. It only posts messages and takes far less; if it is not done by then the mode stays, and the shutter button is never held for longer. |
| `BIRD_EDGES` | `128` | Edges of the shutter button that can wait. A finger makes some 40 in a second. |

- `bird_obey_c120`: At a press goes to C120, or from there back to the mode before it, CH when none is known. The mode before is kept on the card (`mode`).
- `capture_rests`: The high-speed capture of the camera reads the release mode anew at each of its steps: C15 and C30 go one way through its states, C60 and C120 another. A mode that changes on the way leaves a step that never ends, and the capture stands still for good. So the mode changes only while the shutter button is not pressed through, neither a half-press nor AF-ON captures ahead, and the capture rests. In CL and CH with pre-release on, a half-press alone is enough to wait for: `burst-precapture` begins its burst with it.
- `is_c120`: The setting `HIGH_SPEED` may have any value beside C120 and does not count.
- `change_mode`, `line_waits`, `line_goes_on`: The settings change at once, the mode that the capture reads follows a moment later. A press in between would begin in the old mode and end in the new one. So the edges of the shutter button stay in `edge`, in their order, from before the last look at `capture_rests` until the capture has the new mode, and then go on as if they came then; one that the camera already has is left out. An edge whose place is taken and that is not written yet is passed on at the next turn of the worker, which never waits for it.
- `z8_bird_line` (`0x40FD9350`): Every edge comes through here, from the camera or from `burst-precapture`.
- `z8_bird_captures_ahead` (`0x40FDA268`, `0x40FDB59C`, `0x40FDBDC0`): For as long, a half-press or AF-ON focuses without a capture ahead.
- `asks_for_c120`: A press while one still waits takes it back.

## The sign

`modules/bird-af/bird_sign.c`

A button has turned Bird AF: the camera shows a bird and `ON` or `OFF` for `SIGN_MS`, on the monitor and in the finder, at the place under the sign of the image area.

- `bird_obey_sign`: Says what is to be shown, and has the camera draw its signs anew when that changes.
- `z8_bird_signs` (`0x40413064`): The camera has drawn its signs. Ours uses widgets that are free there: the two icons `BIRD_SHAPE` and `BIRD_EDGE` from its font, and the words of a sign that is not shown. `under_fx`: the signs that may stand at the same place; while one of them is shown ours goes `AWAY` px beside it. That is looked up at every drawing, since the finder has other signs there than the monitor.

## Records between tasks

`modules/bird-af/bird_record.c`

- `bird_put`, `bird_get`: One writer, any number of readers. The count at the head of a record is odd while it is written; a reader copies it and takes the copy only when the count was even and the same before and after, four tries at most. After four what the reader has is of no use, so it goes on with what it had.
