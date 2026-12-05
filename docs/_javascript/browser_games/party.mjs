import { actions, button, choose, element, grid, playable, range, shuffle, startPrompt } from './ui.mjs?v=3';

const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ';
const puzzleBoards = ['MESHAILOPRATSNDE', 'CARTONISELDWUGHP', 'PLANOWBESTIRCMED', 'TENTARILCOPSDEAM'];
const dictionary = new Set(`
  AIR ALE APE APT ARC ARE ARK ARM ART ASH ATE AWE BAD BAG BAN BAR BAT BED BEE BET BIT BOW BOX BUS
  CAB CAN CAP CAR CAT COD COG CON COT COW CUE CUP CUT DAY DEN DEW DID DIE DIG DIN DOG DOT DUE DUG
  EAR EAT EEL EGG ELF ELK END ERA FAN FAR FAT FED FEW FIG FIN FIT FIX FOG FOR FOX FRO FUN FUR GAP
  GAS GEL GET GIN GOD GOT GUM GUN GUT HAD HAM HAT HAY HEN HER HEW HID HIM HIP HIS HIT HOG HOT HOW
  HUE HUG HUT ICE ILL INK INN ION IRE JAM JAR JAW JET JOG JOT JOY JUG KEY KID KIT LAD LAG LAP
  LAW LAY LED LEE LEG LET LID LIE LIP LIT LOG LOT LOW MAD MAN MAP MAR MAT MAW MAY MEN MESH MET
  MEW MID MIX MOB MOP MOW MUD MUG NAG NAP NET NEW NIB NIL NIP NIT NOB NOD NOR NOT NOW NUN NUT
  OAK OAR OAT ODE OFF OIL OLD ONE OPT ORB ORE OUR OUT OWE OWL OWN PAD PAL PAN PAP PAR PAT PAW
  PEA PEG PEN PET PEW PIE PIG PIN PIT POD POP POT POW PRO PUB PUN PUT RAG RAM RAN RAP RAT RAW
  RAY RED REP RIB RID RIG RIM RIP ROB ROD ROW RUB RUE RUG RUN RUT SAD SAG SAP SAT SAW SAY SEA
  SEE SET SEW SHE SHY SIC SIP SIR SIS SIT SIX SKI SKY SLY SOB SOD SON SOW SOY SPA SPY STAR STEW
  SUB SUE SUM SUN TAB TAG TAN TAP TAR TEA TEE TEN THE TIE TIN TIP TOE TON TOO TOP TOW TOY TUB
  TUG TUN TWO URN USE VAN VAT VET VIA VIE WAD WAG WAN WAR WAS WAX WAY WEB WED WET WHO WHY WIG
  WIN WIT WOE WOK WON WOO WOW YAK YAM YAP YAW YEA YEN YES YET YEW YOU ZAP ZIP ZOO
  ACHE ACID ACRE ALSO ALTO AMEN ANTIC APEX ARCH AREA ARID ARTS ATOM AUNT AUTO AWAY BAKE BALD BALL
  BAND BANG BANK BARD BARE BARK BARN BASE BATH BEAD BEAK BEAM BEAN BEAR BEAT BEEF BEEN BEER BEET
  BELT BEND BENT BIRD BITE BLOW BLUE BOAR BOAT BODE BOIL BOLD BOLT BOND BONE BOOT BORE BORN BOWL
  BRAG BRAN BREW BRIM BRIT BULB BULK BUMP BUNK BUNT BURN BURR BURY BUSH BUST BUZZ CAFE CAKE CALM
  CAME CAMP CANE CAPE CARD CARE CARP CART CASE CASH CASK CAST CAVE CELL CENT CHAT CHEF CHEW CHIN
  CHIP CHOP CLAM CLAN CLAP CLAW CLAY CLEW CLIP CLOD CLOP CLOT CLUB CLUE COAL COAT CODE COIL COLD
  COLE COLT COMB COME CONE COOK COOL COOP COPE CORD CORE CORK CORM CORN COST COVE CRAB CRAM CRAW
  CREW CROP CROW CUBE CURB CURE CURL CURT DALE DAME DAMP DARE DARK DARN DART DASH DATA DATE DAWN
  DEAL DEAN DEAR DECK DEED DEEP DEER DELI DENT DENY DESK DIAL DICE DILL DIME DINE DING DINT DIRE
  DISH DIVE DOCK DOES DOGS DOLE DOLL DOME DONE DOOM DOOR DOSE DOTE DOUR DOVE DOWN DRAB DRAG DRAW
  DREW DRIP DROP DRUB DRUM DUAL DUCT DUEL DUET DULL DULY DUMB DUMP DUNE DUNG DUNK DUSK DUST DUTY
  EARN EASE EAST EATS ECHO EDGE EDIT EELS ELMS ELSE EMIT ENDS EPIC EVEN EVER EVIL EXAM EXIT FACE
  FACT FADE FAIL FAIR FAKE FALL FAME FANG FARM FAST FATE FATS FAWN FEAR FEAT FEED FEEL FEET FELL
  FELT FEND FERN FEUD FIEF FILE FILL FILM FIND FINE FINK FIRN FIRM FISH FIST FIZZ FLAB FLAG FLAK
  FLAP FLAT FLAW FLEA FLED FLEW FLEX FLIP FLIT FLOC FLOG FLOP FLOW FLUB FLUE FOAL FOAM FOLD FOLK
  FOND FONT FOOD FOOL FOOT FORD FORE FORK FORM FORT FOUL FOUR FOWL FRAY FREE FRET FROM FUEL FULL
  FUME FUND FURL FURY GAIN GAIT GALE GALL GAME GANG GAPE GARB GASH GASP GATE GAUN GAUR GAVE GAWK
  GAYS GAZE GEAR GEEK GENE GENT GERM GILD GILL GILT GIRL GIRT GIST GIVE GLAD GLEE GLEN GLIB GLOB
  GLOW GLUE GLUT GNAT GNAW GOAD GOAL GOAT GOES GOLD GOLF GONE GONG GOOD GORE GORY GOSH GOTH GOUT
  GOWN GRAB GRAD GRAM GRAY GREW GRID GRIM GRIN GRIP GRIT GROG GROW GRUB GULF GULL GULP GUNK GURU
  GYMS HACK HAIL HAIR HALE HALF HALL HALO HALT HAND HANG HARE HARK HARM HARP HASH HATE HAUL HAVE
  HAWK HAYS HAZE HEAD HEAL HEAP HEAR HEAT HEED HEEL HEFT HEIR HELD HELM HELP HEMP HERB HERD HERE
  ABLE ALOE ALOFT BRIM BREAD BROWN CHAIR CLEAN CLEAR COAST CRAFT CRANE CRATE CREST DRAIN DREAM
  EAGER EARTH ENTER FIELD FLARE GLEAN GRACE GRAIN GRAPE GREAT HEART HONEY HORSE HOUSE LEARN LEASH
  LEAST LEMON LIGHT LINEN LION LIVED LOAM LOAN LOPE LORD LORE LORN LOSE LOST LOVE LUNA LURE LUSH
  MAIL MAIN MALE MALT MANE MARE MARS MART MASH MAST MATE MATS MAUL MEAL MEAN MEAT MEET MELD MELT
  MEND MENU MERE MESA MILE MILL MIND MINE MINT MIRE MIST MOAN MOAT MODE MOLD MOLE MOON MOOR
  MORE MOST MOTH MOVE MOWN MULE MUSE MUST NAIL NAME NAPE NAPS NARE NAVE NEAR NEAT NEST NEWS NICE
  NODE NOEL NOIR NONE NOOK NOON NOPE NOSE NOTE NOUN NUBS NUDE NUMB OATH OATS OBEY ODOR OGRE OILS
  OILY OMEN OMIT ONCE ONES ONLY ONTO OOZE OPAL OPEN OPTS ORAL ORCA ORES ORZO OTIC OURS OUST OUTS
  OVAL OVEN OVER OWLS OWNS PACE PACK PACT PAGE PAID PAIL PAIN PAIR PALE PALM PANE PANG PANT PAPA
  PARE PARK PART PASS PAST PATH PAVE PAWN PEAK PEAL PEAR PEAS PEAT PECK PEEL PEER PELT PEND PENT
  PEON PEPS PERK PERM PEST PETS PICK PIER PIES PIKE PILE PILL PIMP PINE PING PINK PINS PINT PION
  PIPE PITH PITS PITY PLAN PLAT PLAY PLEA PLOD PLOP PLOT PLOW PLOY PLUG PLUM PLUS POCK POEM POET
  POKE POLE POLL POLO POMP POND PONE PONY POOL POOR POPE POPS PORE PORK PORT POSE POST POSY POTS
  POUR POUT PRAM PRAT PRAY PREP PREY PRIM PROD PROP PROW PUBE PUCE PUCK PUFF PUGS PUKE PULE PULL
  PULP PUMA PUMP PUNK PUNS PUNT PUNY PUPA PURE PURL PURR PUSH PUSS PUTS PUTT QUAD QUAY QUIP QUIT
  QUIZ RACE RACK RACY RADE RAFT RAGE RAGS RAID RAIL RAIN RAKE RAMP RANG RANK RANT RAPE RAPT RARE
  RASE RASH RASP RATE RATS RAVE RAWS RAYS READ REAL REAM REAP REAR REED REEF REEL REFT REIN RELY
  REND RENT REST RICE RICH RIDE RIFE RIFT RILE RILL RIME RIMS RIND RING RIOT RIPE RIPS RISE RISK
  RITE RITZ ROAD ROAM ROAN ROAR ROBE ROBS ROCK RODE RODS ROIL ROLE ROLL ROMP ROOF ROOK ROOM ROOT
  ROPE ROPY ROSE ROSY ROTE ROTS ROUT ROVE ROWS RUBE RUBS RUBY RUDE RUED RUES RUFF RUGS RUIN RULE
  RUMP RUNE RUNG RUNS RUNT RUSE RUSH RUSK RUST SACK SAGA SAGE SAGO SAGS SAID SAIL SAKE SALE SALT
  SAND SANE SANG SANK SANS SARI SASH SAVE SAWN SEAL SEAM SEAR SEAS SEAT SEED SEEK SEEM SEEN SEER
  SELF SELL SEMI SEND SENT SERA SERF SETH SETS SEWN SEWS SHAD SHAG SHAM SHED SHIN SHIP SHOD SHOE
  SHOO SHOP SHOT SHOW SHUN SHUT SICK SIDE SIFT SIGH SIGN SILK SILL SILO SILT SINE SING SINK SIRE
  SITE SITS SIZE SKEW SKID SKIM SKIN SKIP SKIS SKIT SLAB SLAG SLAM SLAP SLAT SLAW SLAY SLED SLEW
  SLID SLIM SLIP SLIT SLOB SLOP SLOT SLOW SLUG SLUM SLUR SMOG SMUG SNAG SNAP SNIP SNOB SNOT SNOW
  SNUB SNUG SOAK SOAP SOAR SOCK SODA SOFA SOFT SOIL SOLD SOLE SOLO SOME SONG SOON SOOT SORE SORT
  SOUL SOUP SOUR SOWN SOWS SPAN SPAR SPAT SPEC SPED SPEW SPIN SPIT SPOT SPRY SPUD SPUN SPUR STAG
  STAN STAR STAY STEM STEP STET STEW STIR STOP STOW STUB STUD STUN SUCH SUDS SUED SUES SUET SUIT
  SULK SUMO SUNG SUNK SURE SURF SWAB SWAG SWAM SWAN SWAP SWAT SWAY SWIG SWIM SWUM TABS TACK TACT
  TAIL TAKE TALE TALK TALL TAME TAMP TANG TANK TAPE TAPS TARE TARN TARO TARP TART TASK TAUT TAXI
  TEAK TEAL TEAM TEAR TEAS TECH TEED TEEM TEEN TELL TEMP TEND TENS TENT TERM TERN TEST TEXT THAN
  THAT THAW THEE THEM THEN THEW THEY THIN THIS THOU THRU THUD THUG THUS TICK TICS TIDE TIDY TIED
  TIER TIES TIFF TILE TILL TILT TIME TINE TING TINS TINT TINY TIPI TIPS TIRE TOAD TOED TOES TOFU
  TOIL TOLD TOLL TOMB TOME TONE TONG TONY TOOK TOOL TOOT TOPE TOPS TORE TORN TORS TORT TORY TOSS
  TOUR TOUT TOWN TOWS TOYS TRAM TRAP TRAY TREE TREK TRES TREY TRIG TRIM TRIO TRIP TROT TROW TRUE
  TUBA TUBE TUBS TUCK TUFT TUGS TUNA TUNE TUNG TURF TURN TUSK TWIG TWIN TYPE TYRE
  MASON METAL MONEY OCTAL OCEAN OLDER OPERA PANEL PAPER PARTY PASTE PEARL PIANO PILOT PINTO PLAIN
  PLANE PLANT PLATE PLEAT POINT POLAR POWER PRINT RADIO RAISE REACH REACT ROAST ROUTE SCALE SCENT
  SHARE SHEAR SHOUT SLATE SLOPE SMART SOLAR SOUND SPACE SPARE SPEAR SPICE STAIR STALE STAND STARE
  STEAL STEAM STERN STONE STORE STORM STRAP TABLE TALON TEACH TENTH THORN TIGER TOAST TRADE TRAIL
  TRAIN TREND TRIAL TRUCE WATER WHEAT
`.trim().split(/\s+/));

function adjacent(a, b) {
  return a !== b && Math.abs(a % 4 - b % 4) <= 1 && Math.abs(Math.floor(a / 4) - Math.floor(b / 4)) <= 1;
}

export function wordGrid(online) {
  const letters = [...choose(puzzleBoards, online?.random)];
  let players = online?.players ?? 0, turn = 0, path = [], note = '';
  const words = range(players).map(() => new Set());
  function submit(draw) {
    const word = path.map((index) => letters[index]).join('');
    const found = words[turn];
    if (!dictionary.has(word)) note = `${word} is outside this puzzle's word list.`;
    else if (found.has(word)) note = `${word} was already found.`;
    else { found.add(word); note = `${word} scores ${word.length}.`; }
    path = [];
    draw();
  }
  return playable((draw) => {
    if (!players) return { status: 'Choose how to play.', body: [startPrompt(draw, [1, 2, 3, 4], (count) => {
      players = count;
      for (let i = 0; i < players; i++) words.push(new Set());
    })] };
    if (turn >= players) {
      const scores = words.map((found) => [...found].reduce((total, word) => total + word.length, 0));
      const winners = range(players).filter((seat) => scores[seat] === Math.max(...scores));
      const status = players === 1 ? 'Puzzle complete.' : winners.length === 1 ? `Player ${winners[0] + 1} wins.` : 'Tie.';
      return { actor: -1, status, body: words.map((found, seat) => element('p', `Player ${seat + 1}: ${scores[seat]} points. ${[...found].join(', ')}`)) };
    }
    const field = grid(4, 'word-grid');
    letters.forEach((letter, index) => {
      const selected = path.includes(index);
      const valid = !path.length || adjacent(path.at(-1), index);
      const square = `${index % 4 + 1}, row ${Math.floor(index / 4) + 1}`;
      field.append(button(letter, () => {
        if (index === path.at(-1)) path.pop();
        else path.push(index);
        draw();
      }, { label: `${letter}, column ${square}`, pressed: selected, className: 'cell', disabled: selected ? index !== path.at(-1) : !valid }));
    });
    return { actor: turn, status: `Player ${turn + 1}, connect adjacent letters.`, body: [
      field, element('p', path.length ? path.map((i) => letters[i]).join('') : 'Choose at least three letters.', 'game-score'),
      actions(button('Submit word', () => submit(draw), { disabled: path.length < 3 }),
        button('Clear', () => { path = []; note = ''; draw(); }, { disabled: !path.length }),
        button('Finish turn', () => { turn++; path = []; note = ''; draw(); })),
      element('p', note || `${words[turn].size} words found.`),
    ] };
  }, online);
}

const secrets = [
  ['Outdoors', 'COMPASS'], ['Outdoors', 'CAMPSITE'], ['Outdoors', 'TRAILHEAD'], ['Outdoors', 'BACKPACK'],
  ['Outdoors', 'WATERFALL'], ['Outdoors', 'CANTEEN'], ['Radio', 'ANTENNA'], ['Radio', 'REPEATER'],
  ['Radio', 'FREQUENCY'], ['Radio', 'BATTERY'], ['Radio', 'CHANNEL'], ['Radio', 'TELEMETRY'],
  ['Animals', 'RACCOON'], ['Animals', 'SALAMANDER'], ['Animals', 'OTTER'], ['Animals', 'KESTREL'],
  ['Animals', 'MARMOT'], ['Animals', 'WOODPECKER'],
];

export function wordGuess(online) {
  const [topic, secret] = choose(secrets, online?.random);
  let turn = 0;
  const guessed = new Set();
  const allowed = 7;
  return playable((draw) => {
    const misses = [...guessed].filter((letter) => !secret.includes(letter)).length;
    const solved = [...secret].every((letter) => guessed.has(letter));
    const over = solved || misses === allowed;
    const keys = grid(7, 'letters');
    for (const letter of alphabet) {
      keys.append(button(letter, () => { guessed.add(letter); turn = (turn + 1) % (online?.players ?? 1); draw(); }, {
        className: `cell ${guessed.has(letter) && secret.includes(letter) ? 'seat-1' : ''}`,
        disabled: over || guessed.has(letter),
      }));
    }
    return { actor: over ? -1 : turn, status: solved ? (online ? 'You guessed the word together.' : 'You guessed the word.') : over ? `The word was ${secret}.` : `${online ? `Player ${turn + 1}. ` : ''}Category: ${topic}. ${allowed - misses} misses left.`, body: [
      element('p', [...secret].map((letter) => over || guessed.has(letter) ? letter : '_').join(' '), 'game-word'), keys,
    ] };
  }, online);
}

// The first answer in each entry is correct. Shuffle the presented choices once per game.
const questions = [
  ['Which planet has the shortest day?', 'Jupiter', 'Mercury', 'Earth', 'Neptune'],
  ['How many sides does a hexagon have?', 'Six', 'Five', 'Seven', 'Eight'],
  ['Which bird can hover and fly backward?', 'Hummingbird', 'Robin', 'Crow', 'Ostrich'],
  ['What is the largest ocean on Earth?', 'Pacific', 'Atlantic', 'Indian', 'Arctic'],
  ['Which material is the main component of ordinary window glass?', 'Silica', 'Copper', 'Carbon', 'Iron'],
  ['Which unit measures electrical resistance?', 'Ohm', 'Volt', 'Watt', 'Ampere'],
  ['Which continent has the South Pole?', 'Antarctica', 'Asia', 'Australia', 'Africa'],
  ['Which chess piece moves in an L shape?', 'Knight', 'Bishop', 'Rook', 'Queen'],
  ['What color do you get by mixing red and blue light?', 'Magenta', 'Green', 'Yellow', 'Cyan'],
  ['What do tree rings usually record one at a time?', 'Years of growth', 'Hours of daylight', 'Leaf counts', 'Storms'],
  ['Which gas makes up most of Earth\'s atmosphere?', 'Nitrogen', 'Oxygen', 'Argon', 'Carbon dioxide'],
  ['Where was the first modern Olympic Games held in 1896?', 'Athens', 'Paris', 'London', 'Rome'],
  ['Which animal is a marsupial?', 'Wombat', 'Platypus', 'Porcupine', 'Beaver'],
  ['What is the sum of the interior angles of a triangle on a flat surface?', '180 degrees', '90 degrees', '270 degrees', '360 degrees'],
  ['Which compass direction is opposite southeast?', 'Northwest', 'Southwest', 'Northeast', 'West'],
  ['Which instrument records earthquake motion?', 'Seismograph', 'Altimeter', 'Barometer', 'Anemometer'],
];

export function trivia(online) {
  const random = online?.random ?? Math.random;
  const quiz = shuffle(questions, random).slice(0, 8).map(([question, answer, ...other]) => ({ question, answer, choices: shuffle([answer, ...other], random) }));
  let players = online?.players ?? 0, round = 0, turn = 0, scores = Array(players).fill(0);
  function score(answer, draw) {
    if (answer === quiz[round].answer) scores[turn]++;
    turn++;
    draw();
  }
  return playable((draw) => {
    if (!players) return { status: 'Choose how to play.', body: [startPrompt(draw, [1, 2, 3, 4], (count) => {
      players = count;
      scores = Array(count).fill(0);
    })] };
    const board = element('p', scores.map((points, seat) => `P${seat + 1} ${points}/${quiz.length}`).join(' / '), 'game-score');
    if (round === quiz.length) {
      const winners = range(players).filter((seat) => scores[seat] === Math.max(...scores));
      const status = players === 1 ? 'Quiz complete.' : winners.length === 1 ? `Player ${winners[0] + 1} wins.` : 'Tie.';
      return { actor: -1, status, body: [board] };
    }
    const current = quiz[round];
    const prompt = element('p', current.question, 'game-question');
    if (turn === players) return { actor: players - 1, flush: true, status: `Answer: ${current.answer}.`, body: [prompt, board,
      actions(button(round === quiz.length - 1 ? 'Show results' : 'Next question', () => { round++; turn = 0; draw(); })),
    ] };
    const controls = element('div', undefined, 'game-choices');
    controls.append(...current.choices.map((answer) => button(answer, () => score(answer, draw))));
    return { actor: turn, status: `Question ${round + 1} of ${quiz.length}. Player ${turn + 1} to answer.`, body: [prompt, controls] };
  }, online);
}

const pipNames = ['Ones', 'Twos', 'Threes', 'Fours', 'Fives', 'Sixes'];
const diceCategories = [...pipNames, 'Three of a kind', 'Four of a kind', 'Full house', 'Small straight', 'Large straight', 'Five of a kind', 'Chance'];
const sum = (values) => values.reduce((total, value) => total + value, 0);

export function diceScores(dice) {
  const counts = range(6).map((index) => dice.filter((die) => die === index + 1).length);
  const best = Math.max(...counts), total = sum(dice);
  const runs = counts.map((number) => Number(Boolean(number))).join('');
  return [...counts.map((count, index) => count * (index + 1)), best >= 3 ? total : 0,
    best >= 4 ? total : 0, best === 3 && counts.includes(2) ? 25 : 0,
    runs.includes('1111') ? 30 : 0, runs.includes('11111') ? 40 : 0, best === 5 ? 50 : 0, total];
}

export function diceScoring(online) {
  const random = online?.random ?? Math.random;
  let players = online?.players ?? 0, turn = 0, rolls = 0, dice = [], held = new Set();
  let scores = range(players).map(() => Array(diceCategories.length).fill(null));
  const total = (row) => sum(row.map((points) => points ?? 0)) + (sum(row.slice(0, 6).map((points) => points ?? 0)) >= 63 ? 35 : 0);
  return playable((draw) => {
    if (!players) return { status: 'Choose how to play.', body: [startPrompt(draw, [1, 2, 3, 4], (count) => {
      players = count;
      scores = range(count).map(() => Array(diceCategories.length).fill(null));
    })] };
    const totals = scores.map(total);
    const scoreboard = element('p', totals.map((points, seat) => `P${seat + 1}: ${points}`).join(' / '), 'game-score');
    if (scores.every((row) => row.every((points) => points !== null))) {
      const winners = range(players).filter((seat) => totals[seat] === Math.max(...totals));
      return { actor: -1, status: players === 1 ? 'Scorecard complete.' : winners.length === 1 ? `Player ${winners[0] + 1} wins.` : 'Tie.', body: [scoreboard] };
    }
    const tray = grid(5, 'dice');
    range(5).forEach((index) => tray.append(button(dice[index] ? String(dice[index]) : '-', () => {
      if (held.has(index)) held.delete(index);
      else held.add(index);
      draw();
    }, { label: `Die ${index + 1}${dice[index] ? `: ${dice[index]}` : ''}`, key: `die-${index}`,
      className: 'cell', disabled: !rolls || rolls === 3, pressed: held.has(index) })));
    const roll = button(rolls ? 'Roll unheld dice' : 'Roll dice', () => {
      dice = range(5).map((index) => held.has(index) ? dice[index] : 1 + Math.floor(random() * 6));
      rolls++;
      draw();
    }, { disabled: rolls === 3 || held.size === 5 });
    const points = rolls ? diceScores(dice) : [];
    const card = element('div', undefined, 'game-choices two-columns');
    diceCategories.forEach((category, index) => {
      const prior = scores[turn][index];
      card.append(button(`${category}${prior !== null ? `: ${prior} scored` : rolls ? `: ${points[index]}` : ''}`, () => {
        scores[turn][index] = points[index];
        turn = (turn + 1) % players;
        rolls = 0; dice = []; held = new Set();
        draw();
      }, { disabled: prior !== null || !rolls, key: category }));
    });
    return { actor: turn, status: `Player ${turn + 1}. Roll ${rolls} of 3. ${rolls ? 'Keep dice or choose a score.' : 'Roll to start.'}`,
      body: [scoreboard, tray, actions(roll), card] };
  }, online);
}
