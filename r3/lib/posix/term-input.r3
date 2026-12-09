| posix terminal input (shared by lin-term and mac-term)
| PHREDA 2022 - input queue and unit splitting added 2026
|
| The bytes read from stdin go to a queue. nextunit moves ONE unit to bufferin
| (zero filled; its first 8 bytes are the key code that inkey/evtkey return):
|   a byte | an utf-8 character | ESC [ ... final | ESC O x | ESC x | mouse report ESC [ < b ; x ; y M/m
| Keys that arrive together (typing fast, paste) are no longer merged into one key.
|
| An included file does not see the words of its includer, so the pieces that need
| type / .checksize (inevt, getevt, evtkey, .enable-mouse ...) stay in lin-term and mac-term.

^r3/lib/str.r3

##bufferin * 16
#qbuf * 512
#qpos 0 #qlen 0
#ulen 0

#tv 0 0
#fds 0 0

|------- queue -------
:avail | -- n
	qlen qpos - ;

:readable | -- 0/1 ; select() on stdin without waiting
	1 'fds 2dup ! 0 0 'tv libc-select
	0 >? ( drop 1 ; ) drop 0 ;

::kbhit | -- n ; not 0 if there is input waiting
	avail 1? ( ; ) drop
	readable ;

:qread | -- n ; append the waiting bytes to the queue (no wait)
	avail 0? ( 0 'qpos ! 0 'qlen ! ) drop
	qpos 1? ( 'qbuf dup qpos + avail cmove avail 'qlen ! 0 'qpos ! ) drop	| move the unread bytes to the start
	readable 0? ( ; ) drop
	0 'qbuf qlen + 512 qlen - libc-read
	-? ( drop 0 ; )
	dup 'qlen +! ;

:qb | i -- b ; byte i of the unit being read, 0 if it is not in the queue yet
	qpos + qlen >=? ( drop 0 ; ) 'qbuf + c@ $ff and ;	| c@ extends the sign: mask it

|------- unit length -------
:csiend | i -- n ; i = index of the first byte after ESC [ ; n = unit length
	dup qb 0? ( drop ; )
	$40 <? ( drop 1+ csiend ; )
	drop 1+ ;

:esclen | -- n
	1 qb
	0? ( drop 1 ; )			| ESC alone
	$5b =? ( drop 2 csiend ; )	| ESC [ ...
	$4f =? ( drop 3 ; )		| ESC O x
	drop 2 ;			| ESC x (alt)

:rawlen | -- n
	0 qb
	$1b =? ( drop esclen ; )
	$80 <? ( drop 1 ; )
	utf8len 0? ( drop 1 ) ;

::nextunit | -- len ; 0 if there is nothing
	0 'bufferin ! 0 'bufferin 8 + !
	avail 16 <? ( qread drop ) drop		| keep bytes ahead: a sequence is not cut at the end of the queue
	avail 0? ( ; ) drop
	rawlen avail >? ( qread drop ) drop		| incomplete sequence: try to read the rest
	rawlen avail >? ( drop avail ) 'ulen !
	'bufferin 'qbuf qpos + ulen 15 >? ( drop 15 ) cmove
	ulen 'qpos +!
	ulen ;

::inkey | -- key | 0 if no key
	kbhit 0? ( ; ) drop
	nextunit drop
	bufferin ;

|------- Event System (Windows-compatible) -------
##evtmx ##evtmy
##evtmb
##evtmw
::evtmxy evtmx evtmy ;

|--- mode 1006 | SGR button 0,1,2 = left,middle,right -> evtmb bits 0,2,1 (as win-term)
:btnmap | bits -- bits'
	dup 1 and over 2 and 1 << or swap 4 and 1 >> or ;

:dnbtn
	$40 and? ( $1 and 2* 1- neg 'evtmw ! ; )
	$20 and? ( $3 and 3 =? ( 0 'evtmb ! ) drop ; ) | motion: only hover clears
	$3 and 1 swap << btnmap
	evtmb or 'evtmb ! ;

:upbtn
	$40 and? ( $1 and 2* 1- 'evtmw ! ; )
	$3 and 1 swap << btnmap not
	evtmb and 'evtmb ! ;

| Formato: ESC[<button;x;yM o m
::check6 | -- button x y
	0 'evtmw !
	'bufferin 3 +
	getnro swap 1+ | Skip ;
	getnro 'evtmx ! 1+ | Skip ;
	getnro 'evtmy !
	c@ | m 6d M 4d
	$20 nand? ( drop dnbtn ; )
	drop upbtn ;
