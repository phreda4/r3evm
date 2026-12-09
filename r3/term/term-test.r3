| term-test.r3 - console backend test for r3forth (windows, linux, mac)
|
| Run from the repo root:   ./r3lin r3/term/term-test.r3     (linux)
|                           ./r3mac r3/term/term-test.r3     (mac)
|                           r3 r3/term/term-test.r3          (windows)
|
| It writes term-test-report.txt in the current folder. Each line is
|   RESULT PASS|FAIL|SKIP|INFO  name  detail
|
| It never waits for a key by itself. The keyboard / mouse / resize tests run only when
|   term-test.auto    exists : term-test-harness.py types the keys (CI, unattended)
|   term-test.manual  exists : you press each key yourself (15 s per test, no key = SKIP)
| and they are skipped when term-test.noinput exists (harness --no-input).

^r3/lib/console.r3
^r3/lib/str.r3

#npass 0 #nfail 0 #nskip 0
#auto 0 #noinput 0 #manual 0 #keys 0
#tend 0
#tn 0 #tw 0 #tg 0 #lo 0 #hi 0
#kn 0 #kk 0
#lastok 0
#tms 0
#kbuf 0 0
#nl 10
#rs 0 #rn 0
#dbuf * 512

|------- report -------
:logln | str --
	dup .write .cr .flush
	count "term-test-report.txt" append
	'nl 1 "term-test-report.txt" append ;

| detail may live in the shared sprint buffer: copy it first
:result | detail name status --
	'rs ! 'rn ! 'dbuf strcpy
	'dbuf rn rs "RESULT %s %s %s" sprint logln ;

:ok | name --
	"" swap "PASS" result 1 'npass +! ;
:bad | detail name --
	"FAIL" result 1 'nfail +! ;
:skip | detail name --
	"SKIP" result 1 'nskip +! ;
:info | detail name --
	"INFO" result ;

:bool | n -- 0/1
	0? ( ; ) drop 1 ;

|------- comparison helpers -------
:eq | got want name --
	'tn ! 'tw ! 'tg !
	0 'lastok !
	tg tw <>? (
		tw tg "got=%h want=%h" sprint tn bad
		drop ; ) drop
	1 'lastok ! tn ok ;

:inr | v lo hi name --
	'tn ! 'hi ! 'lo ! 'tg !
	tg lo hi in? ( drop tn ok ; )
	"value=%d" sprint tn bad ;

:timeout-res | name --
	auto 1? ( drop "no event in time" swap bad ; ) drop
	"no key pressed" swap skip ;

| got = -1 means timeout
:eqk | got want name --
	'tn ! 'tw ! 'tg !
	0 'lastok !
	tg -1 =? ( drop tn timeout-res ; ) drop
	tg tw tn eq ;

|------- waiting for events -------
:arm | --
	auto 1? ( drop 3000 msec + 'tend ! ; ) drop
	15000 msec + 'tend ! ;

:waitev | -- type|-1
	( inevt 1? ( ; ) drop
		msec tend <?
		drop 5 ms )
	drop -1 ;

:rdkey | -- key|-1|-2
	waitev -1 =? ( ; )
	1 <>? ( drop -2 ; ) drop
	evtkey 0? ( drop rdkey ; ) ;		| key 0 = key released (windows): ignore

|------- harness markers -------
:hexc | n --
	10 <? ( 48 + .emit ; ) 55 + .emit ;
:hex2 | b --
	dup 4 >> $f and hexc $f and hexc ;
:hexstr | adr --
	>a ( ca@+ 1? hex2 ) drop ;

:mk-str | str name --
	"@@WAIT %s SEND " .print
	hexstr .cr .flush ;

:mk-key | key name --
	swap 'kbuf ! 'kbuf swap mk-str ;

:mk-burst | name --
	"@@WAIT %s BURST 400" .println ;

:mk-resize | name --
	"@@WAIT %s RESIZE 80 24" .println ;

:hint
	auto 0? ( drop "   -> manual mode: do it now (15 s)" .println ; ) drop ;

:expect-key | key name --
	'kn ! 'kk !
	kk kn mk-key hint arm
	rdkey kk kn eqk ;

|------- tests without input -------
:t-os
|WIN| "windows" "os" info
|LIN| "linux" "os" info
|MAC| "macos" "os" info
	;

:t-contract
	.getterminfo cols 10 1000 "contract/.getterminfo" inr
	kbhit drop "kbhit exists and can be called" "contract/kbhit" info
	;

:t-size
	rows cols "cols=%d rows=%d" sprint "size" info
	cols 10 1000 "size/cols-sane" inr
	rows 3 500 "size/rows-sane" inr ;

:t-clock
	msec 'tms ! 50 ms msec tms -
	30 400 "clock/sleep50-ms" inr
	msec tms >=? ( drop "clock/monotonic" ok ; ) drop
	"went backwards" "clock/monotonic" bad ;

:t-date
	date 16 >> 2024 2100 "date/year" inr ;

:t-files
	"abc" count "tt_term.tmp" save
	"def" count "tt_term.tmp" append
	here "tt_term.tmp" load 0 swap c!
	here "abcdef" cmpstr 0 "files/save-append-load" eq
	"tt_term.tmp" filexist bool 1 "files/exists" eq
	"tt_term.tmp" delete
	"tt_term.tmp" filexist bool 0 "files/deleted" eq ;

#e-at ( $1b ) "[3;5H"
#e-red ( $1b ) "[31m"
#e-cr ( 13 10 0 )
#e-eur ( $e2 $82 $ac 0 )
#e-rgb ( $1b ) "[38;2;255;128;0m"

:chk-seq | 'expected name --
	'kn ! 'kk !
	here strcpybuf
	here kk cmpstr 0 kn eq ;

:t-buffer
	.cl 5 3 .at 'e-at "buffer/at" chk-seq
	.cl .Red 'e-red "buffer/color-red" chk-seq
	.cl .cr 'e-cr "buffer/cr-is-crlf" chk-seq
	.cl $20AC .uemit 'e-eur "buffer/utf8-euro" chk-seq
	.cl 255 128 0 .fgrgb 'e-rgb "buffer/fgrgb" chk-seq
	.cl $ff8000 .fg32 'e-rgb "buffer/fg32-rrggbb" chk-seq ;

:t-inkey
	( inkey 1? drop ) drop
	msec 'tms ! inkey msec tms -
	0 200 "inkey/nonblocking-ms" inr
	0 "inkey/empty" eq ;

|------- tests with input -------
#ta "ab"
#u2 ( $c3 $a9 0 )
#u3 ( $e2 $82 $ac 0 )
#u4 ( $f0 $9f $98 $80 0 )
#m1 ( $1b ) "[<0;10;5M"
#m2 ( $1b ) "[<0;10;5m"
#m3 ( $1b ) "[<64;10;5M"
#m4 ( $1b ) "[<65;10;5M"

:t-keys
	[ESC] "key-esc" expect-key
	[ENTER] "key-enter" expect-key
	[BACK] "key-back" expect-key
	[TAB] "key-tab" expect-key
	[DEL] "key-del" expect-key
	[INS] "key-ins" expect-key
	[UP] "key-up" expect-key
	[DN] "key-dn" expect-key
	[RI] "key-ri" expect-key
	[LE] "key-le" expect-key
	[PGUP] "key-pgup" expect-key
	[PGDN] "key-pgdn" expect-key
	[HOME] "key-home" expect-key
	[END] "key-end" expect-key
	[SHIFT+TAB] "key-shift+tab" expect-key
	[SHIFT+DEL] "key-shift+del" expect-key
	[SHIFT+INS] "key-shift+ins" expect-key
	[SHIFT+UP] "key-shift+up" expect-key
	[SHIFT+DN] "key-shift+dn" expect-key
	[SHIFT+RI] "key-shift+ri" expect-key
	[SHIFT+LE] "key-shift+le" expect-key
	[SHIFT+PGUP] "key-shift+pgup" expect-key
	[SHIFT+PGDN] "key-shift+pgdn" expect-key
	[SHIFT+HOME] "key-shift+home" expect-key
	[SHIFT+END] "key-shift+end" expect-key
	[F1] "key-f1" expect-key
	[F2] "key-f2" expect-key
	[F3] "key-f3" expect-key
	[F4] "key-f4" expect-key
	[F5] "key-f5" expect-key
	[F6] "key-f6" expect-key
	[F7] "key-f7" expect-key
	[F8] "key-f8" expect-key
	[F9] "key-f9" expect-key
	[F10] "key-f10" expect-key
	[F11] "key-f11" expect-key
	[F12] "key-f12" expect-key
	$61 "key-a" expect-key
	$5a "noecho" expect-key
	$03 "ctrl-c-is-a-key" expect-key
	;

:t-utf8
	'u2 "utf8-2byte" mk-str hint arm
	rdkey $a9c3 "utf8-2byte/code" eqk
	'u3 "utf8-3byte" mk-str hint arm
	rdkey $ac82e2 "utf8-3byte/code" eqk
	'u4 "utf8-4byte" mk-str hint arm
	rdkey $80989ff0 "utf8-4byte/code" eqk ;

:t-typeahead
	'ta "typeahead" mk-str hint arm
	rdkey $61 "typeahead/first" eqk
	arm rdkey $62 "typeahead/second" eqk ;

|--- a big paste: 400 x ( a  ESC[A  e-acute ) typed at once; none may be lost or merged
#bn 0 #bu 0 #be 0 #bo 0 #lastev 0

:burst-cls | key --
	$61 =? ( 1 'bn +! drop ; )
	[UP] =? ( 1 'bu +! drop ; )
	$a9c3 =? ( 1 'be +! drop ; )
	1 'bo +! drop ;

:burst-ev | type --
	0? ( drop 5 ms ; )
	msec 'lastev !
	1 =? ( drop evtkey 0? ( drop ; ) burst-cls ; )
	drop ;

:drain | read events until 1.5 s without any
	msec 'lastev !
	( msec lastev - 1500 <? drop
		inevt burst-ev ) drop ;

:t-burst
	auto 0? ( drop "needs the harness (it types the paste)" "burst" skip ; ) drop
	0 'bn ! 0 'bu ! 0 'be ! 0 'bo !
	"burst" mk-burst
	drain
	bn 400 "burst/a" eq
	bu 400 "burst/up" eq
	be 400 "burst/utf8" eq
	bo 0 "burst/other" eq ;

:t-mouse
	.enable-mouse .flush
	'm1 "mouse-press" mk-str hint arm
	waitev 2 "mouse-press/type" eqk
	lastok 1? ( drop
		evtmx 10 "mouse-press/x" eq
		evtmy 5 "mouse-press/y" eq
		evtmb 1 and 1 "mouse-press/left-btn" eq
		) drop
	'm2 "mouse-release" mk-str hint arm
	waitev 2 "mouse-release/type" eqk
	lastok 1? ( drop
		evtmb 1 and 0 "mouse-release/left-btn" eq
		) drop
	'm3 "mouse-wheel-up" mk-str hint arm
	waitev 2 "mouse-wheel-up/type" eqk
	lastok 1? ( drop
		evtmw 1 "mouse-wheel-up/delta" eq
		) drop
	'm4 "mouse-wheel-dn" mk-str hint arm
	waitev 2 "mouse-wheel-dn/type" eqk
	lastok 1? ( drop
		evtmw -1 "mouse-wheel-dn/delta" eq
		) drop
	.disable-mouse .flush ;

:t-resize
	[ ; ] .onresize
	"resize" mk-resize hint arm
	waitev 4 "resize/event" eqk
	lastok 1? ( drop
		cols 80 "resize/cols" eq
		rows 24 "resize/rows" eq
		) drop ;

:calckeys | -- ; keys = manual, or harness and not --no-input
	manual 1? ( drop 1 'keys ! ; ) drop
	noinput 1? ( drop ; ) drop
	auto 'keys ! ;

:t-input
	keys 0? ( drop "keyboard, mouse and resize tests skipped (use term-test-harness.py, or create term-test.manual)" "input" info ; ) drop
	t-keys t-utf8 t-typeahead t-burst t-mouse t-resize ;

:main
	"term-test-report.txt" delete
	"term-test.auto" filexist bool 'auto !
	"term-test.noinput" filexist bool 'noinput !
	"term-test.manual" filexist bool 'manual !
	calckeys
	"@@START" .println
	t-os t-contract t-size t-clock t-date t-files t-buffer t-inkey
	t-input
	nskip nfail npass "@@DONE pass=%d fail=%d skip=%d" sprint logln ;

: main .free ;
