# KICKOFF

Paste the block below into a fresh session. Everything under
"Reference, unchanged" is the standing material about the project and the
harnesses; it is still accurate and does not need editing between sessions.

---

## The prompt

You are picking up bellowsjs: a browser-native audio engine in TypeScript
published to npm as `bellowsjs`, a header-only C++17 port for microcontrollers
in `packages/bellows-embedded`, and a Vue demo app at bellows.live. Repo:
`/Users/obsidian/Projects/ossuary-projects/bellowsjs`

READ FIRST, in this order, and do not skip them: `CLAUDE.md` (house rules,
strict: no emojis, no em dashes, no stock AI phrasing), `docs/HANDOFF.md`
(state, harnesses, and the numbered list under "Still not done, in the order I
would take it"), `docs/AUDIT-3.md` (the standard for honesty in this repo).

The 2026-08-15 to 17 sessions closed every bookkeeping item, flashed and
measured the board, corrected the audit count from a claimed 73 to a measured
51, and published the embedded library to the Arduino Library Manager and the
PlatformIO registry. The 2026-08-20 session gated the figures thirteen documents
quote, closed seventeen audit findings, audited its own work and reopened two of
them, and released `Bellows@0.1.2`. On 2026-08-21 that session's own work was
audited in turn, `bellowsjs@0.1.9` went to npm, bellows.live was deployed after
six days behind, and the embedded documentation was restructured from nine pages
to sixteen around a tutorial you can hear without owning a board, and that work
was then audited too: three overclaims of mine came out of it and three new
gates went in. Read `docs/DOCS-PLAN.md` and `docs/DOCS-RESEARCH.md` before
touching the docs: the second is the evidence and the first says what it
changed. **The whole state below was re-verified on 2026-09-04 and had not
moved in twelve days. It moved on 2026-09-13.** That session merged both
outstanding branches into `main`: the nine commits of
`audit-backlog-2026-08-23`, which was pull request #2, and a new
`esp32c3-platform` carrying an ESP32-C3 adapter for the embedded library. Both
went in as merge commits, after the whole VERIFY block below was run against the
merged tree rather than against either branch. So the branch-versus-main split
this file used to warn about at every turn is GONE. Any sentence you find
elsewhere still drawing it is older than this paragraph and should be corrected
rather than believed.

The merge found one thing neither branch could have found alone: the embedded
LLM reference was out of sync, because the adapter added a header and the gate
that would have caught it only exists in CI because the OTHER branch added it.
That is the argument for verifying the merged tree and not the two halves.

Downstream of git, as of 2026-11-14: npm serves `bellowsjs@0.5.0` (plugins; the singing voice moved to
`bellows-voice@0.1.0`, github.com/virgilvox/bellows-voice, which the site loads), tagged `v0.5.0`, and bellows.live was deployed from the same commit. Both embedded registries
still serve `Bellows@0.1.2`; the next embedded release is 0.1.3 and would carry the MIT license.
There is no deploy on push. Merging is not
shipping, and this file has confused the two before.

Three claims this repository stated as hard facts were false when checked, and
all three were true when written. CI HAS RUN, dozens of times, and HAS BEEN
WATCHED TO FAIL: 8 failures, seven on a feature branch and one on main. A BOARD HAS
BEEN FLASHED AND HEARD, twice.
`llm.txt` claimed to be exact for a version three releases old. Expect more of
this. **Any sentence in these documents asserting that something has never
happened is older than it looks: spend the one command it takes.** That is not a
rhetorical flourish, it is where four of this repository's document defects came
from.

OBJECTIVE: <replace me. "Still not done" in `docs/HANDOFF.md` has four items.

If you have a board, item 1 is worth more than the other three together. Start
with `00_BringUp`: it has never been run, it is a checklist sketch with a
written pass condition per stage, and its last two stages measure the pitch
dependence of the BLEP oscillator cost, which no test here covers and no amount
of building will tell you. A Teensy 4.0 is the only part that has run anything.
A 3.2 or an LC is the interesting question, because neither has a floating point
unit and this is a float library.

If you do not have a board, in the order I would take them:

  2. The 19 findings tagged `[changes audio]` in `docs/AUDIT-2.md`, which is 16
     open and 3 partial, counted from the file rather than from this sentence.
     This list used to open with a third item, "three audit findings nobody has
     looked at", and it was stale: those three were taken on 2026-08-23 and
     `HANDOFF.md` has said "Done" ever since, thirteen lines from this one
     saying they were the cheapest work available. The bulk of
     what is left and the expensive kind: the string waveguide's bass pitch,
     the `rng` capture lifetime, engine parameters that are silent when
     misspelled. Several want a decision rather than a fix.
  4. The documentation tail, none of which blocks anything. The most valuable
     single piece is Adafruit's rule applied here: every parameter `FIRMWARES`
     exposes as a slider should carry a range worth trying at its declaration
     in the example header, and that is gateable.>

WHAT IS TRUE TODAY, and each of these is checkable in one command:

- **The embedded docs are four trees now, not one list**: a tutorial, how-to
  guides, reference and explanation, grouped that way in the sidebar and in that
  order. The tutorial pages quote no figures on purpose, so nothing in them can
  rot; the reference pages were deliberately NOT softened, because guidance that
  helps a beginner measurably slows down somebody who already knows the
  material. If a future change leaks hand-holding into the reference, that is
  the failure condition, and `docs/DOCS-PLAN.md` says so.
- 33 audit findings are open, 25 plus 8 partial, and since the 2026-09-13 merge
  `main` says so too. `docs/AUDIT-2.md` is the register: every finding
  carries a status and its evidence under its own heading. Do not re-derive the
  count from HANDOFF, which points at the file. 19 are tagged `[changes audio]`
  and the `[under ten minutes]` tag is empty for the first time. It was 51 on
  2026-08-15; 17 of the 20 quick ones were closed on 2026-08-20, then two of
  those came back as PARTIAL when that day's own work was audited. On 2026-08-23
  the last three quick ones were taken and two `[changes audio]` ones closed,
  and auditing those closures opened one new finding, which is why the total
  moved by three rather than five.
- One board, one program, run twice. Nothing has run on a 3.x, an LC, a
  MicroMod or a Daisy, and **nothing has been compared to the browser by ear**.
  42 parity rows, 6349 value rows and 1059 preset values stand in for that and
  are not the same thing.
- `bellowsjs@0.5.0` and `bellows-voice@0.1.0` are on npm and tagged (2026-11-14), and `Bellows@0.1.2` is on both embedded registries.
  Publishing to npm needs a token that bypasses 2FA or an `--otp=<code>`: a plain `npm publish`
  packs the tarball and then returns E403, which reads like a permissions problem. The token in
  `~/.npmrc` on the owner's machine bypasses it (0.1.9 through 0.5.0, and bellows-voice 0.1.0, went out with it).
- `main` carries everything: there are no unmerged branches, and PR #2 is
  closed by the merge rather than open. bellows.live was deployed on 2026-08-21
  and was byte-identical to `main` when compared by content on 2026-09-04, but
  the 2026-09-13 merge moved `apps/workbench` underneath it, so **the site is
  STALE right now and needs a deploy.** **The site is a separate
  question from the push and it has been behind before.** There is no
  deploy-on-push, so a commit touching `apps/workbench` leaves it stale until
  someone runs `doctl apps create-deployment 88dc2901-3334-47d9-9cb5-8b2f1105294d`.
  It went six days and three commits stale in August while this file said it was
  current. Check rather than trust:
  `curl -s https://bellows.live/llm-embedded.txt | head -1` against
  `head -1 apps/workbench/public/llm-embedded.txt`.
- The embedded library is INSTALLABLE from both registries, which is a stronger
  claim than published and was checked on 2026-08-20 by installing it: Arduino
  Library Manager as `Bellows`, from the mirror at `virgilvox/bellows-embedded`,
  and PlatformIO as `virgilvox/Bellows`. 0.1.2 is the current version; the
  install-and-compile check was run against the published 0.1.1, where
  `arduino-cli lib install Bellows@0.1.1` into a clean sketchbook was followed
  by 16 of 17 examples compiling for a Teensy 4.1, the seventeenth being
  `12_DacOut` declining by `#error` because a 4.x has no DAC. It versions
  independently of the npm package, 0.1.2 against 0.3.0, and has its own release
  ritual in HANDOFF. Publishing it found that
  every example failed to compile once installed, which had been true for the
  whole life of the port and which only installing it could reveal.
- 13 of 51 claimed audit closures fell over to a skeptic. The pattern was almost
  always a fix applied to the symptom a finding opens with rather than the cause
  it names four sentences later. Read a finding to its end before closing it.

THE RULES THAT MATTER HERE, learned by being burned:

- A gate you have not watched fail is not a gate. Mutate the thing it guards,
  see it go red, revert, see it go green. If a mutation does not fire, suspect
  the mutation before the gate.
- **Suspect the probe before the artifact.** Twice in two days a check reported
  nothing and the check was what was broken. Grepping a published npm tarball
  for `isSafeInteger(endFrame)` found zero hits and the guard was there: vite
  renames locals, so it reads `isSafeInteger(o)`. A `sed` mutation of a doc page
  matched nothing because the fence is inside a TypeScript template literal
  where every backtick is escaped. Both looked like findings. Neither was.
- **`check-docs.mjs` compares FIGURES against harness output.** A link, a
  `listen` fence, a quoted C++ template signature and a claim about the world
  are none of them figures, which is why there are now four gates over the
  documentation rather than one. Before concluding that something in a document
  is checked, find the gate that checks it.
- **Read the file, not your memory of the handoff.** Three claims written on
  2026-08-21 were false the next morning and all three came from paraphrasing
  this repository's own documents instead of opening the code: every ported
  engine does NOT use the fixed-point phase accumulator, every example does NOT
  call `AudioMemory()` last, and the reference DOES say what each engine is for.
- Numbers in documents rot exactly like generated files.
  `node tools/check-docs.mjs --check` is the control, and it now covers 611
  figures across 19 documents. Note that only the copy of that number lower
  down this file is machine-checked: the gate matches per line, and this
  copy is wrapped, so it has to be edited by hand.
- A wrong engine parameter name is silent at every layer of the browser
  library. `fillDefaults` copies only spec names and `setParam` returns early on
  an unknown one, neither warns, and the type checker cannot see it because
  `param(name: string, value: number)` takes anything. The last session shipped
  an FM electric piano with no tine and an acid bass with no filter sweep for
  exactly this reason. If you add a control, check the name against the engine's
  ParamSpec list and then LISTEN to it move.
- On a board, `AudioMemory()` is what opens the audio interrupt. Anything
  initialised after it can be rendered before it is ready. Init first.
- Do not trust a loader that says SUCCESS. PlatformIO's `teensy-gui` protocol
  reports success for having opened an application. Use
  `teensy_loader_cli -w -s -v` and look for `Found HalfKay Bootloader`. It is at
  `~/.platformio/packages/tool-teensy/teensy_loader_cli` and is not on PATH.
- A claim about the world goes stale in a way a figure does not, and nothing
  here checks one. "CI has never run" and "nothing has been flashed to a board"
  were both stated as hard facts in this file for weeks after they stopped being
  true. If a sentence asserts an absence, spend the one command it takes.
- A fix that answers a finding's headline has not necessarily answered the
  finding. Of 51 audit closures claimed on evidence, 13 fell over to a skeptic,
  and almost all of them had guarded the symptom named in the first sentence
  while the cause named in the fourth was untouched.
- Teensy 3.x firmware is not reproducible. Every build writes a fresh
  compile-time timestamp into `RTC_TSR`, so a 3.x `.hex` differs by three bytes
  on every sweep and only a larger diff is news. The 4.x images are byte stable.

VERIFY, and none of these is optional:

```
npm test -w packages/bellows                        1498 tests in 101 files, all green
npx tsc --noEmit -p packages/bellows                clean, and it covers the TESTS,
                                                    which the build's tsconfig does not
npx vue-tsc --noEmit -p apps/workbench              clean
npm run check:examples -w apps/workbench            60 javascript examples
npm run check:embedded -w apps/workbench            36 C++ snippets compile
npm run check:catalogue -w apps/workbench           25 entries, 24 voice builders
npm run check:presets -w apps/workbench             50 presets sound, at pitch
npm run check:listen -w apps/workbench              every listen fence is real
npm run check:links -w apps/workbench               every doc link resolves
npm run check:signatures -w apps/workbench          quoted C++ matches the headers

# The regenerate-and-diff gates. These only fail if you regenerate and then
# look, which is why a local run kept missing them and CI kept catching them.
npm run gen:sim -w apps/workbench          && git diff --exit-code -- apps/workbench/src/lib/sim/sources.gen.ts
npm run gen:llm -w apps/workbench          && git diff --exit-code -- apps/workbench/public/llm.txt
npm run gen:llm-embedded -w apps/workbench && git diff --exit-code -- apps/workbench/public/llm-embedded.txt
npm run gen:worklet -w packages/bellows    && git diff --exit-code -- packages/bellows/src/kernel/worklet-code.gen.ts

# Build AFTER the generators and BEFORE the embedded checks, and not because
# anything changed. gen:worklet rewrites a file under src/ with identical
# content, which moves its mtime, and gen-tables --check compares mtimes rather
# than content, so it then refuses a dist it considers stale. Running this block
# top to bottom without this line fails on the penultimate step for no reason at
# all. Measured, not guessed.
npm run build -w packages/bellows

cd packages/bellows-embedded && npm run parity:check     42 rows, prng exactly 0
cd packages/bellows-embedded && npm run tables:check     6349 value rows
cd packages/bellows-embedded && npm run presets:check    50 presets, 1059 values
cd packages/bellows-embedded && npm run params:check     243 defaults, 44 units
cd packages/bellows-embedded && npm run ratecheck        9 templates size off the macro
cd packages/bellows-embedded && npm run fastmath         the polynomial approximations
cd packages/bellows-embedded && npm run memsafety        ASan and UBSan, 8 rates
cd packages/bellows-embedded && npm run memsafety:fastmath
cd packages/bellows-embedded && npm run fastmath:xtensa  the Xtensa floor and reciprocal paths
cd packages/bellows-embedded && npm run memsafety:xtensa
cd packages/bellows-embedded && npm run theory2:check    33,860 theory and sequencing rows
cd packages/bellows-embedded && npm run io:check         319,727 lines of parsed files
cd packages/bellows-embedded && npm run io:asan          the readers under ASan and UBSan
cd packages/bellows-embedded && node tools/gen-tables.mjs --check
cd packages/bellows-embedded && node tools/check-docs.mjs --check
cd packages/bellows-embedded && npm run check:package     both published artifacts
cd packages/bellows-embedded && npm run check:esp32c3     the ESP32-C3 adapter's target guard

# The WebAssembly module, built double. Needs clang with a wasm32 target and
# runs from the repo root.
npm run gen:check -w packages/bellows-wasm          its two generated tables match the ParamSpecs
npm test -w packages/bellows-wasm                   151 unit rows, 43 kernel cases, 29 analysis rows
npm run theory2:wasm -w packages/bellows-embedded   every row identical to the TypeScript
npm run io:wasm -w packages/bellows-embedded        every line identical to the TypeScript
npm run test:float -w packages/bellows-wasm         the float build still hashes as it did
npm run tables:wasm -w packages/bellows-embedded    6349 value rows, identical in the module
npm run presets:wasm -w packages/bellows-embedded   1059 preset values, identical in the module
cd packages/bellows && BELLOWS_WASM_REAL=float npx vite-node ../bellows-wasm/test/analysis.mjs
                                                    the analysis rows in the float build
npm run check:wasm -w packages/bellows              dist/bellows.wasm matches the glue
cd packages/bellows-wasm && node tools/browser-test.mjs
                                                    headless Chrome: the plugin, the kernel, boot()
npm run build -w apps/workbench                     the site builds
```

Those six embedded lines from `params:check` down to `memsafety:fastmath` were in `ci.yml`
and not in this block until 2026-08-21, which is the same gap that put a stale generated file
on a published release commit six days earlier. If you add a gate, add it here in the same
commit: `grep -E "run: npm run |run: node tools" .github/workflows/ci.yml` against this block
is the check, and it is worth running when either changes.

`gen-tables --check` refuses to run against a stale `dist`, so
`npm run build -w packages/bellows` first if you have touched the library.

And listen to it. The playground's samples were wrong three times in ways that
typechecked and built, and the only thing that caught them was playing them and
measuring the output. A scripted click does not unlock an AudioContext; one real
click unlocks it for the session, after which scripted auditions work.

---

## Reference, unchanged


A prompt for starting a fresh session on this repository with no prior context. Copy the block
below, replace the OBJECTIVE line, and paste it as the first message.

It is deliberately front-loaded: the point is that the session does not spend its first twenty
tool calls rediscovering what `docs/HANDOFF.md` already says.

Keep this file current. The fastest way to make a kickoff useless is to let it describe a
repository that no longer exists.

---

```
You are picking up bellowsjs: a browser-native audio engine in TypeScript published to npm as
bellowsjs, a header-only C++17 port for microcontrollers, and a Vue demo app. Repo:
/Users/obsidian/Projects/ossuary-projects/bellowsjs

OBJECTIVE: <replace me. docs/HANDOFF.md has "The work queue, in the order I would take it",
split into work that needs no judgement call and work that needs mine. Start at the top of the
first list unless I say otherwise.>

READ FIRST, in this order, before touching anything:
  1. CLAUDE.md          house rules. Strict, and not suggestions.
  2. docs/HANDOFF.md    state, the plan, the harnesses, the traps. The two sections that save
                        the most time are "The verification harnesses" and "Things that are not
                        obvious from the code".
  3. docs/AUDIT-2.md    the current audit. 95 findings from a whole-repo pass, each carrying a
                        status blockquote under its heading with the evidence for it: 30 open,
                        7 partial, 52 closed, 5 refuted, 1 not a defect, as of 2026-08-20.
                        That file is the register. Do not re-derive the count from HANDOFF.
  4. docs/AUDIT.md      the earlier audit, findings 1 to 20. Findings 10 and 11 carry a
                        correction saying CI has never run. The correction is stale and the
                        claim in it is false: CI has run dozens of times, with 8 failures,
                        seven of them pull requests on a feature branch and one on main.
                        The findings read correctly as written.
  5. docs/HARDWARE.md   the embedded port, every flash and RAM number, and "Making it smaller",
                        which records what was measured and deliberately NOT taken.
  6. docs/LANDSCAPE.md  what else exists on the web and in hardware, where this library actually
                        leads and where it does not, where the instrument algorithms come from,
                        and what the research implies as work. Every claim in it is labelled
                        MEASURED, SOURCED or SECONDHAND; respect that distinction when you cite
                        it, because an earlier untraceable claim had to be withdrawn.

WHERE THINGS STAND
- packages/bellows is the library and the source of truth for all DSP. tsc clean, golden render
  green, and the whole suite passing. The file and test counts live in docs/HANDOFF.md and
  nowhere else, because nothing checks them and two copies of a count are two chances to be
  wrong: this prompt used to carry a third and a fourth, and all four disagreed.
- packages/bellows-embedded is the C++ port. 52 headers, compiling standalone and combined for
  Cortex-M7 and M4. All seventeen examples build as real Teensy 4.1 firmware except the one that
  declines with an #error because a 4.x has no DAC, and examples/daisy_onekick links against real
  libDaisy. This line said 43 headers and five examples until 2026-08-20, thirteen lines away
  from another that said 51.
- Parity passes on 42 rows with the PRNG bit exact, plus 6349 exactly-compared value
  rows for the parts that make no sound.
- BOTH OF THE THINGS THIS SECTION USED TO SAY HAD NOT HAPPENED HAVE NOW HAPPENED, and the
  correction is worth reading rather than skipping, because both were stated here as hard
  facts for weeks after they stopped being true:
    A BOARD HAS BEEN FLASHED AND HEARD. A Teensy 4.0 runs 17_WorkstationI2S, which is
    07_Workstation summed to mono, through a MAX98357A at 33.8 to 46.5 percent CPU and a
    47.3 percent running maximum, measured twice on two builds. That is one
    board and one program. Nothing else has been run, and neither implementation has been
    compared to the other by ear.
    CI HAS RUN, dozens of times, and has failed 8 of them. Seven of the eight are
    pull requests on the milestone-2-and-bringup branch. The total is deliberately not
    written here: it moves on every push and it has been stale in this file twice. THE EIGHTH IS ON MAIN, `863cd43`,
    the 0.1.8 release commit, where the `llm.txt` regenerate-and-diff gate went red because
    the version was bumped after the regenerate rather than before. An earlier version of
    this paragraph said every run on main was green, which was false when it was written and
    contradicted this repository's own account of that release. The failures are the part
    that matters, because a gate nobody has watched fail is a gate nobody should trust, and
    this one has been watched, including on a commit that had already been published.
    Check with `gh run list --workflow=ci.yml --limit 200` rather than believing this line:
    it is a dated reading and it has been wrong in both directions.
    The first attempt at this correction said "twelve runs, all green" because it read the
    list at its default limit, which is the same error one line up in a shorter form.

HARD RULES (from CLAUDE.md, non-negotiable)
- No emojis anywhere. No em dashes: use commas, periods, colons, parentheses.
- No AI attribution in commits. No Co-Authored-By, no "Generated with". Plain imperative commit
  messages. The whole history is clean of this; keep it that way.
- Avoid stock AI phrasing: delve, dive into, seamless, robust, leverage, utilize, comprehensive,
  cutting-edge, elevate, empower, unleash, supercharge, "It's important to note", "In
  conclusion", "Additionally," as a sentence opener.
- Comments explain WHY, naming the algorithm and its source where there is one.
- Test driven. Nothing allocates on the audio path at steady state. 12-EDO is a default, never
  an assumption. Dependency direction is one way and never imports upward.

VERIFY EVERYTHING WITH THESE. Run them before you claim anything works.
  packages/bellows:            npm test                     all green, no count quoted here
                               npx tsc --noEmit
                               npm run gen:worklet          then confirm no git diff
  packages/bellows-embedded:   npm run parity               42 rows against the TypeScript
                               npm run tables               6349 value rows, compared exactly
                               npm run fastmath             polynomial accuracy against libm
                               npm run memsafety            ASan and UBSan, 0.5x to 4x rate
                               npm run memsafety:fastmath   the same under BELLOWS_FAST_MATH
                               ./tools/size-report.sh       flash and RAM per sketch
                               EXTRA_CXXFLAGS=-DBELLOWS_FAST_MATH=1 ./tools/size-report.sh
                               node tools/gen-tables.mjs --check
                               node tools/check-docs.mjs --check

TRAPS THAT WILL BITE YOU, in the order they are likely to
1. The AudioWorklet ships as a CHECKED-IN GENERATED STRING. Change anything under src/kernel,
   src/engines, src/fx, src/dsp or src/core and you must rerun
   npm run gen:worklet -w packages/bellows. The whole suite stays green if you forget, because
   tests use renderOffline which imports source directly, and realtime silently runs the old
   DSP. This has already happened once. CI would catch it if CI ran.
2. Every documented number rots. A change moves a sketch and the tables quoting it are left
   behind; that happened four times in one session, and a second audit then found sixteen more.
   node tools/check-docs.mjs --check is the control, and it now covers 640 figures across
   docs/HARDWARE.md, the embedded README, examples/README.md, docs/HANDOFF.md, docs/ENGINEERING.md,
   this file, both top-level READMEs and ten of the site's TypeScript files, against the size report, the sketch symbol tables, parity, tables, fastmath and
   vitest list.
   It does NOT cover the whole-firmware Teensy table, the Daisy table, the ns tables, the board
   capacity table, the newlib-against-fastmath byte comparison or the bundle size in the release
   ritual. If you write a figure a command can print, add it to check-docs.mjs in the same
   commit. Note that it pins the ARM toolchain to the version docs/HARDWARE.md names: the two
   installed on this machine disagree on 45 of the 46 size rows, so a report run under the other
   one looks like a repository-wide regression and is not one.
3. Never add a global registry to the C++ port. One kick through a string-keyed registry of five
   engines costs 30568 bytes of flash and 30872 of RAM against 3760 and 1100 direct.
   bellows/bank.h gives runtime dispatch at byte-identical cost.
4. Golden renders: test/golden/piece-a.f32 must never change unless you intend a DSP change.
   Never set GOLDEN_UPDATE to make a test pass.
5. Gates are set from measurement at roughly ten times the observed value. Do not widen one to
   make it pass; find out which side moved. And a gate nobody has watched fail is a gate nobody
   should trust, so mutation test anything you add.
6. Check a new test for VACUITY, and mutation testing is how you check. Two parity rows added
   for effects that had none passed immediately and measured nothing: the shared driver feeds
   noise at 0.25, which never reaches a limiter's -0.3 dB ceiling or falls under a gate's
   -40 dB threshold. When a mutation does not fire, suspect the mutation first: the first
   limiter mutation moved a variable used only as the threshold test, not the one the gain
   reduction is computed from. A gate that passes on silence, or on a fixture whose
   constructor signature is wrong, passes for the wrong reason. That has already happened here.
7. Do not attribute firmware bytes to this library by symbol name. It is header-only templates,
   so its code inlines into the sketch's functions under the sketch's names, while sketch code
   that merely mentions a bellows type takes a bellows-looking one. Build twice and subtract.
8. Do not quote wall-clock ns from a microbenchmark as a property of the code. The same
   oscillator through two harnesses on one machine gave 22.6 and 59.8 ns per sample. Quote the
   ratio, measure both ends in one process, and prefer a countable quantity.
9. On PlatformIO's teensy platform, board_build.usb_type is silently ignored (use
   -D USB_MIDI_SERIAL) and it still defaults to gnu++14 (use build_unflags).

HOW TO WORK
- Read the relevant TypeScript before porting or changing anything. It is the source of truth.
- Make the change, then prove it with the harness that covers it. If no harness covers it, that
  is the first thing to build, and say so.
- Measure rather than estimate, and say which you did. Several figures in this repository were
  estimated by subtraction and presented as measured, and every one of them was wrong.
- Commit in logical chunks with plain imperative messages. Do not commit until the relevant
  gates pass.
- If you find something I got wrong, say so plainly rather than working around it. Two separate
  audits found real bugs in code that had already been reviewed and shipped.
```

---

## Variants

Replace the OBJECTIVE line with one of these.

```
OBJECTIVE: The unambiguous list in docs/HANDOFF.md, "The work queue", is finished. Take what
it turned up instead: the six buffer-owning C++ classes that size storage from a template int
and compute indices from the rate given to Init(). Pluck was the one that corrupted memory and
is fixed; the rest clamp, so they detune or stop sweeping silently, and npm run memsafety
proves only that they are memory safe. Decide the policy with me first (clamp quietly, report,
or size at Init), because it changes seven public classes. Then make config.h honest:
BELLOWS_SAMPLE_RATE claims to size delay lines and pluck loops and those two hardcode 48000.
```

```
OBJECTIVE: DONE, and kept here because the shape of it recurs. ci.yml is on the default
branch and has run dozens of times, with 8 failures, seven of them pull requests on a
feature branch and one on main, the 0.1.8 release commit. The sentences in
docs/AUDIT.md and
docs/HANDOFF.md that said CI had never run were corrected on 2026-08-15, after sitting there
as hard facts for weeks past the point they stopped being true. If you are looking for work
of this kind, the general form is: grep the documents for a sentence asserting an absence,
then spend the one command it takes to check it.
```

```
OBJECTIVE: Flash and validate on real hardware. I have a Teensy 4.1 and a Rev D audio shield.
Start with examples/00_BringUp, a checklist sketch with a written procedure in its README. The
measurement that matters most is the BLEP pitch-cost comparison it prints: the same eight
voices low and six octaves up. Confirm or refute the reciprocal-hoist cycle win in
dsp/oscillators.h while you are there, which is documented as unmeasured on purpose.
```

```
OBJECTIVE: The three DSP findings that change rendered output, from docs/AUDIT-2.md. The west
coast fold chain runs at 1x with no antialiasing; the BLAMP table's drift-removal step is the
wrong correction and costs the triangle 20 to 45 dB; the string waveguide plays audibly flat
below about 165 Hz. Each one moves the golden render, so measure first, show me the before and
after spectra, and regenerate the fixture only alongside the change that explains it.
```

```
OBJECTIVE: Milestone 3 in docs/HANDOFF.md. Port the theory and seq layers that are still
TypeScript only: markov (needs a fixed-capacity rewrite, the JS keys contexts by
JSON.stringify), pattern, transport, time, progressions, voicelead, scala. Each one gets a row
in tables.mjs with an exact comparison. Note that parallel agents cannot edit tables.mjs and
tables.cpp concurrently; either serialise that or split the harness per module first.
```

```
OBJECTIVE: The strategic list in docs/HANDOFF.md, "The work queue", which comes out of the
landscape research in docs/LANDSCAPE.md. Start with int16 delay storage behind a template
parameter, float staying the default: delay buffers are 86 percent of RAM in s5_all even after
exact sizing, and this is the Teensy Audio Library's own central decision. Measure the
quantisation cost before shipping it, do not assume it. Then make the scale layer tuning-aware,
which is both a correctness fix and the thing that makes the microtonality claim true.
```

```
OBJECTIVE: Milestone 5, the wire. Keep bellows.live as the composition brain and put only the
audio kernel on the board. KernelEvent is already flat and numeric on both sides with matching
enum values. Build the host side (serialise from Transport.scheduleHorizon over USB serial,
eight events per second at sixteenths and 120 bpm) and the device side (a lock-free
single-producer ring feeding the kernel, plus a sample clock the host lookahead targets).
```

```
OBJECTIVE: Three pieces of work on the simulator page and the embedded port, in this order,
because the third depends on the first two.

1. PORT MARKOV TO THE EMBEDDED LIBRARY.
   packages/bellows/src/seq/markov.ts is 183 lines and is one of the last seq modules that is
   TypeScript only. It cannot be transcribed: it keys contexts with JSON.stringify into a Map
   and grows without bound, and this library allocates nothing and sizes every buffer from a
   template parameter. So it needs a fixed-capacity rewrite: a template on alphabet size and
   maximum contexts, a flat table indexed by a packed context rather than a string key, and the
   documented backoff from order k down to 0 preserved exactly. Read seq/lsystem.h first: it is
   the closest thing already ported, it solves the same "grow a sequence without a heap"
   problem, and its header explains the truncation contract it chose.
   Then give it a row in test/parity/tables.cpp and tables.mjs. Markov draws from an rng, and
   the arp rows already establish how that is handled: "Random is excluded on both sides: it
   draws from an rng." Do the same, or make the draw comparable and say how. A wrong transition
   table plays a confident, plausible, wrong melody and no audio test can hear it, which is the
   sentence at the top of that harness and the reason it exists.

2. A COMPOSER LEVEL EXAMPLE.
   Everything shipped so far is one idea per sketch. What is missing is the one that argues for
   the library: several engines at once, a sequencer driving them, effects on a bus, all seeded
   so two boards produce the same piece. test/sketches/p3_workstation.cpp is already that shape
   as a size profile (8 VA, 8 Pluck, a kit, a delay and an EQ) but it is not an example and it
   makes no music. Build the example version: euclidean rhythms on the kit, a markov melody
   from the port above, a bass line, a plate or delay send, and one PRNG root forked per part.
   It has to fit a Teensy 4.x and say plainly which boards it does not fit, measured with
   examples/build-matrix.sh rather than assumed. apps/workbench/src/lib/composer.ts is the
   browser equivalent and is worth reading for structure, not for porting.

3. THE SIMULATOR LAYOUT, WHICH IS STILL WRONG.
   apps/workbench/src/views/SimulatorView.vue is sixteen panels. It was a single column, then a
   two-up grid, and it is still a scroll. The shape it wants is a console: a strip that does not
   scroll away holding RUN, the output picker and the status, and one switchable area beneath it
   for BOARD, CODE, PARAMETERS, INPUTS and FLASH. That is the change that removes scrolling
   rather than rearranging it. The board diagram is also drawn as a tall thin SVG next to empty
   paper; a Teensy is a rectangle and the drawing should use the width it has.
   Match the app: tokens from styles/forge.css only, never a literal hex, panels as .panel plus
   .panel-title with the number in the <em>, plain <button> with .lit for the active one. The
   design notes are in docs/HANDOFF.md under the simulator section, and the four traps there are
   real and cost time: NoteValue treats a bare number as MIDI, a scripted click does not unlock
   an AudioContext, samples must be read off the firmware rather than written from memory, and
   KeepAlive means onDeactivated matters.

VERIFY. This short list belongs to the objective above and is NOT the full block: the
current one is under "VERIFY, and none of these is optional" near the top of this file, and
it is roughly twice as long. This one carried "34 audio rows" until 2026-08-21, a figure two
sessions stale, which is what a second copy of a verify list is for.
  npm test -w packages/bellows                          1498 tests in 101 files
  npm run typecheck -w apps/workbench                   vue-tsc
  npm run check:examples -w apps/workbench              the 49 site examples still resolve
  npm run gen:sim -w apps/workbench && git diff --exit-code -- apps/workbench/src/lib/sim/sources.gen.ts
  cd packages/bellows-embedded && npm run tables:check   the new markov rows
  cd packages/bellows-embedded && npm run parity:check   every audio row
  cd packages/bellows-embedded && node tools/check-docs.mjs --check
  cd packages/bellows-embedded/examples && ./build-matrix.sh 07_YourExample

And listen to it. The simulator's samples were wrong three times in ways that typechecked and
built, and the only thing that caught them was playing them and measuring the output.
```
