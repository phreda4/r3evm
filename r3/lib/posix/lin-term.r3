| console words linux - Enhanced and Consistent
| PHREDA 2022 - Updated 2025
^r3/lib/posix/posix.r3
^r3/lib/mem.r3
^r3/lib/parse.r3

::type 1 -rot libc-write drop ;

#sterm * 64		| termios structure copy (0=no copy)
#flgs

|#define F_DUPFD 0 /* Duplicate file descriptor */
|#define F_GETFD 1 /* Get file descriptor flags */
|#define F_SETFD 2 /* Set file descriptor flags */
|#define F_GETFL 3 /* Get file status flags */
|#define F_SETFL 4 /* Set file status flags */
|#define OFF_IFLAG  0   // 4 bytes, uint32
|#define OFF_OFLAG  4   // 4 bytes, uint32
|#define OFF_CFLAG  8   // 4 bytes, uint32
|#define OFF_LFLAG  12  // 4 bytes, uint32
|#define OFF_LINE   16  // 1 byte
|#define OFF_CC     17  // 32 bytes
|------- Initialization -------
| raw mode with cfmakeraw (as mac-term): no echo, no line mode, no ISIG, no OPOST ...
| struct termios (linux): c_cc starts at byte 17, c_cc[VTIME=5] c_cc[VMIN=6]
::.reterm | --
	sterm 0? ( 0 'sterm libc-tcgetattr ) drop
	0 here libc-tcgetattr
	here libc-cfmakeraw
	0 here 23 + c!		| c_cc[VMIN] = 0
	1 here 22 + c!		| c_cc[VTIME] = 1 (0.1 s)
	0 0 here libc-tcsetattr
	;

#showc ( $1B $5B $3f $32 $35 $68 )
::.free | --
	'showc 6 type
	|0 2 flgs libc-fcntl drop  ??
	0 0 'sterm libc-tcsetattr 
	0 'sterm !
	;

|------- Console Information -------
##rows ##cols
#prevrc 0

::.getterminfo | --
	1 $5413 'flgs libc-ioctl | TIOCGWINSZ
	flgs dup 16 >> $ffff and 'cols ! $ffff and 'rows ! ;

:.getrc rows 16 << cols or ;

|------- Resize Detection -------
#on-resize 0 | callback address
#lastchk 0

| the size is read at most every 100 ms (an ioctl per poll was too much)
::.checksize | -- evt
	on-resize 0? ( ; )
	msec dup lastchk - 100 <? ( 3drop 0 ; ) drop 'lastchk !
	.getterminfo
	.getrc prevrc =? ( 2drop 0 ; ) 'prevrc !
	ex 4 ;

::.onresize | 'callback -
    'on-resize ! ;

|------- Keyboard Input and Events (shared with mac) -------
^r3/lib/posix/term-input.r3

::inevt | -- type | 0 if no event
	kbhit 0? ( drop .checksize ; ) drop
	nextunit 0? ( ; )
	6 >? ( drop
		bufferin $ffffff and
		$3c5b1b =? ( drop check6 2 ; ) | #EVT_MOUSE 2
		) drop
	1 ; |#EVT_KEY 1

::getevt | -- type | wait for event
	( inevt 0? drop 10 ms ) ;

::evtkey | -- key
	bufferin ;

#enable_sgr ( $1B $5B $3F $31 $30 $30 $36 $68 )
#enable_1002 ( $1B $5B $3F $31 $30 $30 $33 $68 ) |>>3
#disable_sgr ( $1B $5B $3F $31 $30 $30 $36 $6C )
#disable_1002 ( $1B $5B $3F $31 $30 $30 $33 $6C ) |>>3

::.enable-mouse
	'enable_1002 8 type
	'enable_sgr 8 type
	;

::.disable-mouse
	'disable_sgr 8 type
	'disable_1002 8 type
	;

:
	.reterm
	.getterminfo
	.getrc 'prevrc ! 
| Set locale to UTF-8 (LC_ALL = 6; C.UTF-8 is on every glibc/musl, en_US.UTF-8 may not exist)
	6 "C.UTF-8" libc-setlocale 0? ( drop 6 "en_US.UTF-8" libc-setlocale ) drop
	;
	