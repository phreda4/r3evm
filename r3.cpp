////////////////////////////////////////////////////////////
// r3 concatenative programing language - Pablo Hugo Reda
//
// Compiler to dword-code and virtual machine for r3 lang, 
//  with cell size of 64 bits, 
//

//#define DEBUG

#include <stdio.h>
#include <stdlib.h>
#include <cstring>

#if defined(__linux__) || defined(__APPLE__) || defined(__HAIKU__)

#include <dlfcn.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <stdint.h>

typedef int64_t __int64; 
typedef int32_t __int32; 
typedef int16_t __int16; 
typedef uint64_t __uint64; 
typedef uint32_t __uint32; 
typedef uint16_t __uint16; 

#else	// WINDOWS
#include <windows.h>

typedef unsigned __int64 __uint64;
typedef unsigned __int32 __uint32; 
typedef unsigned __int16 __uint16;  

#endif

//----------------------
/*------COMPILER------*/
//----------------------
// 0-imm 1-code 2-data 3-reserve 4-bytes 5-qwords
int modo=0; 

char *cerror=0;
char *werror;

int boot=-1;

int memcsize=0;
int memc=0;
int *memcode;

int memdsize=0xA00000;			// 10MB data 
int memd=0;
char *memdata;

char path[1024];

//---- includes
struct Include { char *nombre;char *str; };

int cntincludes;
struct Include includes[128];
int cntstacki;
int stacki[128];

//---- local dicctionary
struct Indice {	char *nombre;int mem;int info; };

int cntdicc;
int dicclocal;
struct Indice dicc[8192];

//----- aux stack for compilation
int level;
int cntstacka;
int stacka[256];
int lastblock;

void iniA(void) { cntstacka=0; }
void pushA(int n) { stacka[cntstacka++]=n; }
int popA(void) { return stacka[--cntstacka]; }

// defined for 0 (the builtins are not)
static inline int iclz(__int64 x) { return x?__builtin_clzll(x):64; }
static inline int ictz(__int64 x) { return x?__builtin_ctzll(x):64; }

/* 
static inline __int64 isqrt(__int64 value)
{
if (value==0) return 0;
int bshft = (63-iclz(value))>>1;  // spot the difference!
__int64 g = 0;
__int64 b = 1<<bshft;
do {
	__int64 temp = (g+g+b)<<bshft;
	if (value >= temp) { g += b;value -= temp;	}
	b>>=1;
} while (bshft--);
return g;
}
*/

static inline __int64 isqrt(__int64 value)
{ return __builtin_sqrt((double)value); }
	
// same results as i2fp f2fp fp2f fp2i of r3/lib/math.r3 (truncation)
static inline __int64 tofloat(__int64 x,int bias) {
if (!x) return 0;
unsigned long long u=x<0?0ULL-(unsigned long long)x:(unsigned long long)x;
int sh=__builtin_clzll(u)-40;
unsigned long long m=sh>=0?u<<sh:u>>-sh;
return (x<0?0x80000000LL:0)|((long long)(bias-sh)<<23)|(m&0x7fffff);
}
static inline __int64 fromfloat(__int64 f,int frac) {
int e=(f>>23)&0xff;
if (!e) return 0;				// zero and denormals
__int64 m=(f&0x7fffff)|0x800000;
int sh=e-150+frac;
if (sh>39) sh=39;				// saturate: too big, inf, nan
m=sh>=0?m<<sh:(sh>-64?m>>-sh:0);
return (f&0x80000000)?-m:m;		// bit 31: sign extended or not
}

//----- internal tokens, replace 8 first names
const char *r3asm[]={
";","LIT1","ADR","CALL","VAR"
};

//------ base dictionary, machine-forth or machine-r3
const char *r3bas[]={
";","(",")","[","]",
"EX",
"0?","1?","+?","-?", 								
"<?",">?","=?",">=?","<=?","<>?","AND?","NAND?","IN?",
"DUP","DROP","OVER","PICK2","PICK3","PICK4","SWAP","NIP",
"ROT","-ROT","2DUP","2DROP","3DROP","4DROP","2OVER","2SWAP",
">R","R>","R@",
"AND","OR","XOR","NAND",
"+","-","*","/",
"<<",">>",">>>",
"MOD","/MOD","*/","*>>","<</",
"NOT","NEG","ABS","SQRT","CLZ","CTZ","MIN","MAX",
"I2FP","F2FP","FP2I","FP2F",
"@","C@","W@","D@",
"@+","C@+","W@+","D@+",
"!","C!","W!","D!",
"!+","C!+","W!+","D!+",
"+!","C+!","W+!","D+!",
">A","A>","A+",
"A@","A!","A@+","A!+",
"CA@","CA!","CA@+","CA!+",
"DA@","DA!","DA@+","DA!+",
">B","B>","B+",
"B@","B!","B@+","B!+",
"CB@","CB!","CB@+","CB!+",
"DB@","DB!","DB@+","DB!+",
"AB[","]BA",
"MOVE","MOVE>","FILL",
"CMOVE","CMOVE>","CFILL",
"DMOVE","DMOVE>","DFILL",
"MEM",

"LOADLIB","GETPROC",
"SYS0","SYS1","SYS2","SYS3","SYS4","SYS5",
"SYS6","SYS7","SYS8","SYS9","SYS10",

//".",".S",
"",// !!cut the dicc!!!
#ifdef DEBUG
/**/
"JMP","JMPR","LIT2","LIT3","LITF",	// internal only
"AND_L","OR_L","XOR_L","NAND_L",	// OPTIMIZATION WORDS
"+_L","-_L","*_L","/_L",
"<<_L",">>_L",">>>_L",
"MOD_L","/MOD_L","* /_L",
"*>>_L","<</_L",
"*>>16_L","<<16/_L",
"*>>16","<<16/",
"MIN_L","MAX_L",
"DROP_L","DROP_V","+_V","0!",
"<?_L",">?_L","=?_L",">=?_L","<=?_L","<>?_L","AN?_L","NA?_L",
"<<>>_",">>AND_",
"+@_","+C@_","+W@_","+D@_",
"+!_","+!C_","+!W_","+!D_",
"1<<+@","2<<+@","3<<+@",
"1<<+@C","2<<+@C","3<<+@C",
"1<<+@W","2<<+@W","3<<+@W",
"1<<+@D","2<<+@D","3<<+@D",
"1<<+!","2<<+!","3<<+!",
"1<<+!C","2<<+!C","3<<+!C",
"1<<+!W","2<<+!W","3<<+!W",
"1<<+!D","2<<+!D","3<<+!D",
"AA1","BA1",
"av@","avC@","avW@","avD@",
"av@+","avC@+","avW@+","avD@+",
"av!","avC!","avW!","avD!",
"av!+","avC!+","avW!+","avD!+",
"av+!","avC+!","avW+!","avD+!",
/**/
#endif
};


//////////////////////////////////////
// DEBUG -- remove when all work ok
//////////////////////////////////////
#ifdef DEBUG
void printword(char *s)
{
while (*s>32) putchar(*s++);
putchar(' ');
}

void printcode(int n)
{
if ((n&0xff)<5 && n!=0) {
	printf(r3asm[n&0xff]);printf(" %x",n>>8);
} else if (((n&0xff)>=IFL && (n&0xff)<=IFNAND) || (n&0xff)==JMPR) {	
	printf(r3bas[n&0xff]);printf(" >> %d",n>>8);
} else if ((n&0xff)>=IFL1 && (n&0xff)<=IFNAND1) {	
	printf(r3bas[n&0xff]);printf(" %d",n>>16);printf(" >> %d",n<<16>>24);
} else if ((n&0xff)>SYSCALL10 ) {
	printf(r3bas[(n&0xff)+1]);printf(" %x",n>>8);	
} else 
	printf(r3bas[n&0xff]);
printf("\r\n");
}

void dumpcode()
{
printf("code\r\n");
printf("boot:%x\r\n",boot);
for(int i=1;i<memc;i++) {
	printf("%x:%x:",i,memcode[i]);
	printcode(memcode[i]);
	if ((memcode[i]&0xff)>=AFECH) printf("***\r\n");
	}
printf("\r\n");
}

void dumpinc()
{
printf("includes\r\n");
for(int i=0;i<cntincludes;i++) {
	printf("%d. ",i);
	printword(includes[i].nombre);
	printf("\r\n");
	}
for(int i=0;i<cntstacki;i++) {
	printf("%d. %d\r\n",i,stacki[i]);
	}
}

void dumpdicc()
{
printf("diccionario\r\n");
for(int i=0;i<cntdicc;i++) {
	printf("%d. ",i);
	printword(dicc[i].nombre);
	printf("%x ",dicc[i].mem);	
	printf("%x \r\n",dicc[i].info);	
	}
}

#endif

//------ enumaration for table jump
enum {
FIN,LIT,ADR,CALL,VAR, 
EX,
ZIF,UIF,PIF,NIF,
IFL,IFG,IFE,IFGE,IFLE,IFNE,IFAND,IFNAND,IFBT,
DUP,DROP,OVER,PICK2,PICK3,PICK4,SWAP,NIP,
ROT,MROT,DUP2,DROP2,DROP3,DROP4,OVER2,SWAP2,
TOR,RFROM,ERRE,
AND,OR,XOR,NAND,
ADD,SUB,MUL,DIV,
SHL,SHR,SHR0,
MOD,DIVMOD,MULDIV,MULSHR,CDIVSH,
NOT,NEG,ABS,CSQRT,CLZ,CTZ,MIN,MAX,
I2FP,F2FP,FP2I,FP2F,
FECH,CFECH,WFECH,DFECH,
FECHPLUS,CFECHPLUS,WFECHPLUS,DFECHPLUS,
STOR,CSTOR,WSTOR,DSTOR,
STOREPLUS,CSTOREPLUS,WSTOREPLUS,DSTOREPLUS,
INCSTOR,CINCSTOR,WINCSTOR,DINCSTOR,
TOA,ATO,AA,
AF,AS,AFA,ASA,
CAF,CAS,CAFA,CASA,
DAF,DAS,DAFA,DASA,
TOB,BTO,BA,
BF,BS,BFA,BSA,
CBF,CBS,CBFA,CBSA,
DBF,DBS,DBFA,DBSA,
SAVEAB,LOADBA,
MOVED,MOVEA,FILL,
CMOVED,CMOVEA,CFILL,
DMOVED,DMOVEA,DFILL,
MEM,
LOADLIB,GETPROCA,
SYSCALL0,SYSCALL1,SYSCALL2,SYSCALL3,SYSCALL4,SYSCALL5,
SYSCALL6,SYSCALL7,SYSCALL8,SYSCALL9,SYSCALL10,
//DOT,DOTS,
//ENDWORD, // !! cut the dicc !!!
JMP,JMPR,LIT2,LIT3,LITF,	// internal
AND1,OR1,XOR1,NAND1,		// OPTIMIZATION WORDS
ADD1,SUB1,MUL1,DIV1,
SHL1,SHR1,SHR01,
MOD1,DIVMOD1,MULDIV1,
MULSHR1,CDIVSH1,
MULSHR2,CDIVSH2,
MULSHR3,CDIVSH3,
MIN1,MAX1,
IFL1,IFG1,IFE1,IFGE1,IFLE1,IFNE1,IFAND1,IFNAND1,
SHLR,SHLAR,
FECHa,CFECHa,WFECHa,DFECHa,
STORa,CSTORa,WSTORa,DSTORa,
FECH1,FECH2,FECH3,
CFECH1,CFECH2,CFECH3,
WFECH1,WFECH2,WFECH3,
DFECH1,DFECH2,DFECH3,
STOR1,STOR2,STOR3,
CSTOR1,CSTOR2,CSTOR3,
WSTOR1,WSTOR2,WSTOR3,
DSTOR1,DSTOR2,DSTOR3,
AA1,BA1,

AFECH,ACFECH,AWFECH,ADFECH,
AFECHPLUS,ACFECHPLUS,AWFECHPLUS,ADFECHPLUS,
ASTOR,ACSTOR,AWSTOR,ADSTOR,
ASTOREPLUS,ACSTOREPLUS,AWSTOREPLUS,ADSTOREPLUS,
AINCSTOR,ACINCSTOR,AWINCSTOR,ADINCSTOR,

VFECH,VCFECH,VWFECH,VDFECH,
VFECHPLUS,VCFECHPLUS,VWFECHPLUS,VDFECHPLUS,
VSTOR,VCSTOR,VWSTOR,VDSTOR,
VSTOREPLUS,VCSTOREPLUS,VWSTOREPLUS,VDSTOREPLUS,
VINCSTOR,VCINCSTOR,VWINCSTOR,VDINCSTOR,

DROPLIT,DROPVAR,ADDVAR,STOR0	// 252..255, the table is full

};

//////////////////////////////////////
// Compiler: from text to dwordcodes
//////////////////////////////////////

// scan for a valid number begin in *p char
// return number in global var "nro"

__int64 nro=0;

int isNro(char *p)
{
//if (*p=='&') { p++;nro=*p;return -1;} // codigo ascii
int dig=0,signo=0,base;
if (*p=='-') { p++;signo=1; } else if (*p=='+') p++;
if ((unsigned char)*p<33) return 0;// no es numero
switch(*p) {
  case '$': base=16;p++;break;// hexa
  case '%': base=2;p++;break;// binario
  default:  base=10;break; 
  }; 
nro=0;if ((unsigned char)*p<33) return 0;// no es numero
while ((unsigned char)*p>32) {
  if (base!=10 && *p=='.') dig=0;  
  else if (*p<='9') dig=*p-'0'; 
  else if (*p>='a') dig=*p-'a'+10;  
  else if (*p>='A') dig=*p-'A'+10;  
  else return 0;
  if (dig<0 || dig>=base) return 0;
  nro*=base;nro+=dig;
  p++;
  };
if (signo==1) nro=-nro;  
return -1; 
};

// scan for a valid fixed point number begin in *p char
// return number in global var "nro"

int isNrof(char *p)         // decimal punto fijo 16.16
{
__int64 parte0;
int dig=0,signo=0;
if (*p=='-') { p++;signo=1; } else if (*p=='+') p++;
if ((unsigned char)*p<33) return 0;// no es numero
nro=0;
while ((unsigned char)*p>32) {
  if (*p=='.') { parte0=nro;nro=1;if (*(p+1)<33) return 0; } 
  else  {
  	if (*p<='9') dig=*p-'0'; else dig=-1;
  	if (dig<0 || dig>9) return 0;
  	nro=(nro*10)+dig;
  	}
  p++;
  };  
int decim=1;
__int64 num=nro;
while (num>1) { decim*=10;num/=10; }
num=0x10000*nro/decim;
nro=(num&0xffff)|(parte0<<16);
if (signo==1) nro=-nro;
return -1; 
};

// uppercase a char
char toupp(char c)
{ 
return c&0xdf;
}

// compare two words, until space	
int strequal(char *s1,char *s2)
{
while ((unsigned char)*s1>32) {
	if (toupp(*s2++)!=toupp(*s1++)) return 0;
	}
if (((unsigned char)*s2)>32) return 0;
return -1;
}
	
// advance pointer with space	
char *trim(char *s)	
{
while (((unsigned char)*s)<33&&*s!=0) s++;
return s;
}

// advance to next word
char *nextw(char *s)	
{
while (((unsigned char)*s)>32) s++;
return s;
}

// advance to next line
char *nextcr(char *s)	
{
while (((unsigned char)*s)>31||*s==9) s++;
return s;
}

// advance to next string ("), admit "" for insert " in a string, multiline is ok too
char *nextstr(char *s) 
{
s++;
while (*s!=0) { if (*s==34) { s++;if (*s!=34) { s++;break; } } s++; }
return s;
}

// ask for a word in the basic dicc
int isBas(char *p)
{    
nro=0;
char **m=(char**)r3bas;
while (**m!=0) { if (strequal(*m,p)) return -1; 
	*m++;nro++; }
return 0;  
};

// ask for a word in the dicc, calculate local or exported too
int isWord(char *p) 
{ 
int i=cntdicc;
while (--i>-1) { 
	if (strequal(dicc[i].nombre,p) && ((dicc[i].info&1)==1 || i>=dicclocal)) return i;
	}
return -1;
};

// DROP LIT -> DROPLIT, DROP VAR -> DROPVAR
// It is done late, when the push can not be combined with what follows.
// Never when a jump target (lastblock) is after the DROP.
int nofuse=0;

static int fusedrop(int d)
{
if (d<1 || nofuse || lastblock>d || memcode[d]!=DROP) return 0;
int t=memcode[d+1],k=t&0xff;
if (k==LIT) memcode[d]=(t^LIT)|DROPLIT;
else if (k==VAR) memcode[d]=(t^VAR)|DROPVAR;
else return 0;
for (int i=d+1;i<memc-1;i++) memcode[i]=memcode[i+1];
memc--;
return 1;
}

// compile a token (int)
void codetok(int nro) 
{ 
int k=nro&0xff;
if (k!=JMPR) {		// the offsets of a block are already calculated
	if (!fusedrop(memc-3) && k!=LIT && k!=ADR && k!=VAR) fusedrop(memc-2);
	}
memcode[memc++]=nro; 
}

// close variable definition with a place when no definition
void closevar() 
{
if (cntdicc==0) return;
//if (!dicc[cntdicc-1].info&0x10) return; // prev is var
if (!(dicc[cntdicc-1].info&0x10)) return; // prev is var
if (dicc[cntdicc-1].mem<memd) return;  		// have val
memdata[memd]=0;memd+=8; // now 64 bits
}

// compile data definition, a VAR
void compilaDATA(char *str) 
{ 
int ex=0;
closevar();
if (*(str+1)=='#') { ex=1;str++; } // exported
dicc[cntdicc].nombre=str+1;
//memd+=memd&3; // align data!!!
dicc[cntdicc].mem=memd;
dicc[cntdicc].info=ex|0x10;	// 0x10 es dato
cntdicc++;
modo=2;
}

// compile a code definition, a WORD	
void compilaCODE(char *str) 
{ 
int ex=0;
closevar();
lastblock=memc;
if (*(str+1)==':') { ex=1;str++; } // exported
dicc[cntdicc].nombre=str+1;
dicc[cntdicc].mem=memc;
dicc[cntdicc].info=ex;	// 0x10 es dato
cntdicc++;
if (*(str+1)<33) { 
	ex=boot;boot=memc; 
	if (ex!=-1) { codetok((ex<<8)|CALL); } // call to prev boot code
	}
modo=1;
lastblock=memc;
}

// store in datamemory a string
int datasave(char *str) 
{
int r=memd;
for(;*str!=0;str++) { 
	if (*str==34) { str++;if (*str!=34) break; }
	memdata[memd++]=*str;
	}
memdata[memd++]=0;	
return r;
}

// compile a string, in code save the token to retrieve too.
void compilaSTR(char *str) 
{
str++;
int ini=datasave(str);	
if (modo<2) codetok((ini<<8)|ADR); // lit data
}

// Store in datamemory a number or reserve mem
void datanro(__int64 n) { 
char *p=&memdata[memd];	
switch(modo){
	case 2:*(__int64*)p=(__int64)n;memd+=8;break;
	case 3:	for(int i=0;i<n;i++) { *p++=0; };memd+=n;break;
	case 4:*p=(char)n;memd+=1;break;
	case 5:*(int*)p=(int)n;memd+=4;break;
	}
}

// Compile adress of var
void compilaADDR(int n) 
{
if (modo>1) { 
	if ((dicc[n].info&0x10)==0)
		datanro(dicc[n].mem);
	else
		datanro((__int64)&memdata[dicc[n].mem]);	
	return; 
	}
codetok((dicc[n].mem<<8)+LIT+((dicc[n].info>>4)&1));  //1 code 2 data
}

// Compile literal
void compilaLIT(__int64 n) 
{
if (modo>1) { datanro(n);return; }
int token=n;
codetok((token<<8)|LIT); 
if ((token<<8>>8)==n) return;
/* FAST but insegure for optimization */
/*
memc--;
memcode[memc++]=LITF; 
*(__int64*)&memcode[memc]=n;
memc+=2;
*/
/* SLOW but not false token */
token=n>>24;
codetok((token<<8)|LIT2); 
if ((token<<8>>8)==(n>>24)) return;
token=n>>48;
codetok((token<<8)|LIT3); 
}

// Start block code (
void blockIn(void)
{
pushA(memc);
level++;
lastblock=memc;
}

// solve conditional void
int solvejmp(int from,int to) 
{
int whi=0;
for (int i=from;i<to;i++) {
	int op=memcode[i]&0xff;
	if (op>=ZIF && op<=IFBT && (memcode[i]>>8)==0) { // patch while 
		memcode[i]|=(memc-i)<<8;	// full dir
		whi=1;
	} else if (op>=IFL1 && op<=IFNAND1 && (memcode[i]&0xff00)==0) { // patch while 
		memcode[i]|=((memc-i)<<8)&0xff00; // byte dir
		whi=1;
		}
	}
return whi;
}

// end block )
void blockOut(void)
{
int from=popA();
int dist=memc-from;
if (solvejmp(from,memc)) { // salta
	codetok((-(dist+1)<<8)|JMPR); 	// jmpr
} else { // patch if	
	if ((memcode[from-1]&0xff)>=IFL1 && (memcode[from-1]&0xff)<=IFNAND1) { 
		memcode[from-1]|=(dist<<8)&0xff00;	// byte dir
	} else {
		memcode[from-1]|=(dist<<8);		// full dir
		}
	}
level--;	
lastblock=memc;
}

// start anonymous definition (adress only word)
void anonIn(void)
{
pushA(memc);
lastblock=memc;
codetok(JMP);	
level++;
lastblock=memc;
}

// end anonymous definition, save adress in stack
void anonOut(void)
{
int from=popA();
memcode[from]|=(memc<<8);	// patch jmp
lastblock=memc;
codetok((from+1)<<8|LIT);
level--;	
lastblock=memc;
}

// dicc base in data definition
void dataMAC(int n)
{
if (n==1) modo=4; // (	bytes
if (n==2) modo=2; // )
if (n==3) modo=5; // [	qwords
if (n==4) modo=2; // ]
if (n==MUL) modo=3; // * reserva bytes Qword Dword Kbytes
}

inline __int64 lite(int tok) { return (tok>>8); }

inline void back(__int64 n) { memc-=2;compilaLIT(n); }
inline void back1(__int64 n) { memc--;compilaLIT(n); }

int constfold(int n,int tok1,int tok2) // TOS,NOS
{ __int64 t;
switch(n) {
	case AND: t=lite(tok1)&lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case OR: t=lite(tok1)|lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case XOR: t=lite(tok1)^lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case NAND: t=(~lite(tok1))&lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case ADD: t=lite(tok1)+lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case SUB: t=lite(tok2)-lite(tok1);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case MUL: t=lite(tok1)*lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case DIV: t=lite(tok2)/lite(tok1);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case SHL: t=lite(tok2)<<lite(tok1);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case SHR: t=lite(tok2)>>lite(tok1);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case SHR0: t=(__uint64)(lite(tok2))>>lite(tok1);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case MOD: t=lite(tok2)%lite(tok1);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	//case DIVMOD: t=lite(tok1)&lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	//case MULDIV: t=lite(tok1)&lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	//case MULSHR: t=lite(tok1)&lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	//case CDIVSH: t=lite(tok1)&lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case NOT: t=~lite(tok1);back1(t);return 1; 
	case NEG: t=-lite(tok1);back1(t);return 1;
	case ABS: t=lite(tok1);if (t<0)t=-t;back1(t);return 1;
	case CSQRT: t=isqrt(lite(tok1));back1(t);return 1;
	case CLZ: t=iclz(lite(tok1));back1(t);return 1;
	case I2FP: back1(tofloat(lite(tok1),150));return 1;
	case F2FP: back1(tofloat(lite(tok1),134));return 1;
	case FP2I: back1(fromfloat(lite(tok1),0));return 1;
	case FP2F: back1(fromfloat(lite(tok1),16));return 1;
	case CTZ: t=ictz(lite(tok1));back1(t);return 1;
	case MIN: t=lite(tok1)<lite(tok2)?lite(tok1):lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	case MAX: t=lite(tok1)>lite(tok2)?lite(tok1):lite(tok2);if ((tok2&0xff)==LIT) { back(t);return 1; } break;
	}
	
return 0;
}
// compile word from base diccionary
void compilaMAC(int n) 
{
int tokpre=(lastblock==memc)?0:memcode[memc-1];
int tokpre2=(lastblock>=(memc-1))?0:memcode[memc-2];
if (modo>1) { dataMAC(n);return; }
if (n==0) { 					// ;
	if (level==0) { 
		modo=0; 
		if (memc-dicc[cntdicc-1].mem<4) dicc[cntdicc-1].info|=2; // INLINE (until 3 tokens)
	} else {
		dicc[cntdicc-1].info|=4; // multi ;
		}
	if ((tokpre&0xff)==CALL) { // avoid jmp to block
		memcode[memc-1]=(tokpre^CALL)|JMP; // call->jmp avoid ret
		return;
		}
	}
if (n==1) { blockIn();return; }		//(	etiqueta
if (n==2) { blockOut();return; }	//)	salto
if (n==3) { dicc[cntdicc-1].info|=4;anonIn();return; }		//[	salto:etiqueta
if (n==4) { dicc[cntdicc-1].info|=4;anonOut();return; }		//]	etiqueta;push

///////////////////////// OPTIMIZATION
// CONSTANT FOLDING
if (n>=AND && n<=FP2F && (tokpre&0xff)==LIT) {
	if (constfold(n,tokpre,tokpre2)==1) return;
	}
// optimize conditional jump to short version
if (n>=IFL && n<=IFNAND && (tokpre&0xff)==LIT && (tokpre<<8>>16)==(tokpre>>8)) { 
	memcode[memc-1]=((tokpre<<8)&0xffff0000)|(n-IFL+IFL1);
	return; 
	}
// NRO MIN / NRO MAX
if ((n==MIN||n==MAX) && (tokpre&0xff)==LIT) {
	memcode[memc-1]=(tokpre^LIT)|((n==MIN)?MIN1:MAX1);
	return;
	}
// SHLR  (<<)(>>)
if (n==SHR && (tokpre&0xff)==LIT && (tokpre2&0xff)==SHL1) {
	memcode[memc-2]=((tokpre<<8)&0xff0000)|(tokpre2&0xff00)|SHLR;
	memc--;
	return; 	
	}
// SHLAR  (>>)(and) 18 bit mask 
if (n==AND && (tokpre&0xff)==LIT && (tokpre2&0xff)==SHR1 && (tokpre&0xfc000000)==0) {
	memcode[memc-2]=((tokpre<<6)&0xffffc000)|(tokpre2&0x3f00)|SHLAR;
	memc--;
	return; 	
	}
// LIT 16 *>> <</
if ((n==MULSHR || n==CDIVSH) && (tokpre==((16<<8)|LIT))) {
	if ((tokpre2&0xff)==LIT) {
		memcode[memc-2]=(tokpre2&0xffffff00)|(n-MULSHR+MULSHR2);
		memc--;
		return; 	
		}
	memcode[memc-1]=(n-MULSHR+MULSHR3); // 16 *>> <</
	return; 	
	}
// optimize operation with constant (NRO OP)
if (n>=AND && n<=CDIVSH && (tokpre&0xff)==LIT) { 
	memcode[memc-1]=(tokpre^LIT)|(n-ADD+ADD1);
	return; 
	}
if (n>=FECH && n<=DFECH) {
	if ((tokpre&0xff)==ADD1) { // cte + @ c@ w@ d@ 	
		memcode[memc-1]=(tokpre^ADD1)|(n-FECH+FECHa);
		return;
		}
	if ((tokpre&0xff)==ADD && (tokpre2&0xff)==SHL1 && (tokpre2>>8)<4 && (tokpre2>>8)>0) { // 1|2|3 << + @ c@ w@ d@
		memcode[memc-2]=FECH1+((n-FECH)*3)+(tokpre2>>8)-1; // 0 1 2 3 * + 1 2 3 
		memc--;
		return;
		}
	}		
if (n>=STOR && n<=DSTOR) {
	if ((tokpre&0xff)==ADD1) { // cte + ! c! w! d!
		memcode[memc-1]=(tokpre^ADD1)|(n-STOR+STORa);
		return;
		}
	if ((tokpre&0xff)==ADD && (tokpre2&0xff)==SHL1 && (tokpre2>>8)<4 && (tokpre2>>8)>0) { // 1|2|3 << + ! c! w! d!
		memcode[memc-2]=STOR1+((n-STOR)*3)+(tokpre2>>8)-1; // 0 1 2 3 * + 1 2 3 
		memc--;
		return;
		}
	}
// cte a+ b+
if ((tokpre&0xff)==LIT && (n==AA||n==BA)) {
	memcode[memc-1]=(tokpre^LIT)|((n==AA)?AA1:BA1);
	return;
	}
// 0 'var !
if (n==STOR && (tokpre&0xff)==ADR && tokpre2==LIT) {
	memcode[memc-2]=(tokpre^ADR)|STOR0;
	memc--;
	return;
	}
// var +
if (n==ADD && (tokpre&0xff)==VAR) {
	memcode[memc-1]=(tokpre&~0xff)|ADDVAR;
	return;
	}
// 'adr !..+!
if (n>=FECH && n<=DINCSTOR) {
	if ((tokpre&0xff)==ADR) {
		memcode[memc-1]=(tokpre^ADR)|(n-FECH+AFECH);
		return;
		}
	if ((tokpre&0xff)==VAR) {
		memcode[memc-1]=(tokpre^VAR)|(n-FECH+VFECH);
		return;
		}
	}
// ALWAYS VAR SYSCALL !!!
if (n>=SYSCALL0 && n<=SYSCALL10 && (tokpre&0xff)==VAR) {
	memcode[memc-1]=(tokpre^VAR)|n;
	return;
	} // show error if not??

///////////////////////// OPTIMIZATION
codetok(n);	
}

void compilainline(int memt) 
{
int i,jumps=0;
for(i=memt;(memcode[i]!=0)&&(memcode[i]&0xff)!=JMP;i++) {
	int k=memcode[i]&0xff;
	if (k==JMPR||(k>=ZIF&&k<=IFBT)||(k>=IFL1&&k<=IFNAND1)) jumps=1;
	}
nofuse=jumps;
for(i=memt;(memcode[i]!=0)&&(memcode[i]&0xff)!=JMP;i++) {
	if (memcode[i]>=AND&&memcode[i]<=BA) { 
		compilaMAC(memcode[i]);
	} else { 
		codetok(memcode[i]);
		}
	}
if ((memcode[i]&0xff)==JMP) {
	codetok((memcode[i]^JMP)|CALL);
	}
nofuse=0;
if (jumps) lastblock=memc;	// there are jump targets inside
}

// compile word
void compilaWORD(int n) 
{
if (modo>1) { datanro(n);return; }
//printf("COMPILA %x (%x)\n",dicc[n].mem,dicc[n].info);
if ((dicc[n].info&6)==2) { 
	//printword(dicc[n].nombre);printf(" INLINE %x (%x)\n",dicc[n].mem,dicc[n].info);
	compilainline(dicc[n].mem);return; } // INLINE, no ;;
codetok((dicc[n].mem<<8)+CALL+((dicc[n].info>>4)&1));
}

// --- error in code --
void seterror(char *f,char *s)
{
werror=s;
cerror=f;	
}

// print error info 

void printerror(char *name,char *src)
{
int line=1;
char *lc=src,*lca;
char *le,linee[1024];
for (char *p=src;p<cerror;p++)
	if (*p==10) { if (*(p+1)==13) p++;
		line++;lc=p+1;
	} else if (*p==13) { if (*(p+1)==10) p++;
		line++;lc=p+1; }
*nextcr(lc)=0; // 0 in end of line

le=&linee[0];
lca=lc;
while (*lc>31||*lc==9) { *le++=*lc++; };
*le=0;
*nextcr(name)=0;

FILE *errf = fopen("error.log", "w");
fprintf(errf,"FILE:%s LINE:%d CHAR:%ld\r\r\n\n",name,line,cerror-lca);	
fprintf(errf,"%4d|%s\r\n     ",line,linee);
for(char *p=lca;p<cerror;p++) if (*p==9) fprintf(errf,"\t"); else fprintf(errf," ");
fprintf(errf,"^- %s\r\n",werror);	
fclose(errf);
}

static inline int r3tok5(const char *s1, const char *s2)
{
__int32 a, b;
memcpy(&a,s1,4);
memcpy(&b,s2,4);
return a == b;
}

// |WEB| emscripten only
// |HAI| haiku only
// |LIN| linux only
// |WIN| windows only
// |RPI| Raspberry PI only
char *nextcom(char *str)
{
str++;
#if defined(__APPLE__)
  if (r3tok5(str,"MAC|")) {	// mac
    return str+4;
  }
#elif defined(__HAIKU__)
  if (r3tok5(str,"HAI|")) {     // haiku specific
    return str+4;
  }
#elif defined(__linux__) 
  if (r3tok5(str,"LIN|")) {	// linux specific
    return str+4;
  }
#elif defined(__ANDROID__)
  if (r3tok5(str,"AND|")) {	// android
    return str+4;
  }
#elif defined(EMSCRIPTEN)
  if (r3tok5(str,"WEB|")) {	// web specific
    return str+4;
  }
#elif defined(__aarch64__)
  if (r3tok5(str,"RPI|")) {	// raspberry pi specific
    return str+4;
  }
#else
  if (r3tok5(str,"WIN|")) {	// window specific
    return str+4;
  }
#endif
  
  return nextcr(str);
}

// tokeniza string
int r3token(char *str) 
{
level=0;
while(*str!=0) {
	str=trim(str);if (*str==0) return -1;
	switch (*str) {
		case '^':	// include
			str=nextcr(str);break;
		case '|':	// comments	
			str=nextcom(str);break; 
		case '"':	// strings		
			compilaSTR(str);str=nextstr(str);break;
		case ':':	// $3a :  Definicion	// :CODE
			compilaCODE(str);str=nextw(str);break;
		case '#':	// $23 #  Variable	// #DATA
			compilaDATA(str);str=nextw(str);break;	
		case 0x27:	// $27 ' Direccion	// 'ADR
			nro=isWord(str+1);
			if (nro<0) { seterror(str,(char*)"adr not found");return 0; }
			compilaADDR(nro);str=nextw(str);break;		
		default:
			if (isNro(str)||isNrof(str)) { 
				compilaLIT(nro);str=nextw(str);break; }
			if (isBas(str)) { 
				compilaMAC(nro);str=nextw(str);
				if (level<0) { seterror(str,(char*)"Bad block");return 0; }
				break; }
			nro=isWord(str);
			if (nro<0) { seterror(str,(char*)"word not found");return 0; }
			if (modo==1) 
				compilaWORD(nro); 
			else 
				compilaADDR(nro);
			str=nextw(str);break;
		}
	}
return -1;
}

// open, alloc and load file to string in memory
char *openfile(char *from,char *filename)
{
long len;
char *buff;
FILE *f=fopen(filename,"rb");
if (!f) { 
	*nextcr(from)=0;
	FILE *errf = fopen("error.log", "w");	
	fprintf(errf,"FILE:%s\r\n\r\n%s not found\r\n",from,filename);
	fclose(errf);
	cerror=(char*)1;
	return 0;
	}
fseek(f,0,SEEK_END);len=ftell(f);fseek(f,0,SEEK_SET);
buff=(char*)malloc(len+1);
if (fread(buff, 1, len, f) != (size_t)len) { }
fclose(f);
buff[len]=0;
return buff;
/*	
int fd=open(name,O_RDONLY);
int len=lseek(fd,0,SEEK_END);
void *data=mmap(0,len,PROT_READ,MAP_PRIVATE,fd,0);
*/  
}

// include logic, not load many times
int isinclude(char* from,char *str)
{
char filename[1024];
char *fn=filename;	
char *ns=str;	

if (*str=='.') {
	str++;
	strcpy(filename,path);
	while (*fn!=0) fn++;
	}
	
while ((unsigned char)*str>31) { *fn++=*str++; }
*fn=0;
//printf("[%s]",filename);

for (int i=0;i<cntincludes;i++){
	if (strequal(includes[i].nombre,ns)) return -1;
	}
includes[cntincludes].nombre=ns; // ./coso y coso son distintos !!
includes[cntincludes].str=openfile(from,filename); 
cntincludes++;	
return cntincludes-1;
}

// free source code of includes
void freeinc()
{
for (int i=0;i<cntincludes;i++){
	free(includes[i].str);
	}
}

//----------- comments / configuration
// |MEM 640 		set data memory size (in kb) min 1kb
char *syscom(char *str)
{
if (r3tok5(str+1,"MEM ")) {	// memory in Kb
	if (isNro(trim(str+5))) {
		memdsize=nro<<20;
		if (memdsize<1<<20)	memdsize=1<<20; // 1MB min
		}
	}	
return nextcom(str);
}

// resolve includes, recursive definition
void r3includes(char *from,char *str) 
{
if (str==0) return;
//if (*str=='.') { }
	
int ninc;	
while(*str!=0) {
	str=trim(str);
	switch (*str) {
		case '^':	// include
			ninc=isinclude(from,str+1);
			if (ninc>=0) {
				r3includes(includes[ninc].nombre,includes[ninc].str);
				stacki[cntstacki++]=ninc;
				}
			str=nextcr(str);
			break;
		case '|':	// comments	
			str=syscom(str);break;
		case ':':	// code
			modo=1;str=nextw(str);break;
		case '#':	// data	
			modo=0;str=nextw(str);break;			
		case '"':	// strings		
			memcsize+=modo;str=nextstr(str);break;
		default:	// resto
			memcsize+=modo;str=nextw(str);break;
		}
	}
return;
}

// Compile code in file
int r3compile(char *name) 
{
#ifdef DEBUG
fprintf(stderr,"\r\nr3vm - PHREDA\r\n");
fprintf(stderr,"compile:%s...",name);
#endif
char *sourcecode;

strcpy(path,name);// para ^. ahora pone el path del codigo origen
char *aa=path+strlen(path);
while (path<aa) { if (*aa=='/'||*aa=='\\') { *aa=0;break; } aa--; }
 
//printf("*%s*",path);

sourcecode=openfile(name,name);
if (sourcecode==0) return 0;
memcsize=0;
cntincludes=0;
cntstacki=0;
r3includes(name,sourcecode); // load includes

if (cerror!=0) return 0;
//dumpinc();

cntdicc=0;
dicclocal=0;
boot=-1;
memc=1; // direccion 0 para null
memd=0;

#ifdef _WIN32
memcode=(int*)VirtualAlloc(NULL, sizeof(int)*memcsize,MEM_COMMIT|MEM_RESERVE, PAGE_READWRITE);
memdata=(char*)VirtualAlloc(NULL, memdsize,MEM_COMMIT|MEM_RESERVE, PAGE_READWRITE);
#else
memcode=(int*)mmap(NULL,sizeof(int)*memcsize,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
memdata=(char*)mmap(NULL,memdsize,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
#endif
// tokenize includes
for (int i=0;i<cntstacki;i++) {
	if (!r3token(includes[stacki[i]].str)) {
		printerror(includes[stacki[i]].nombre,includes[stacki[i]].str);
		return 0;
		}
	dicclocal=cntdicc;
	}
// last tokenizer		
if (!r3token(sourcecode)) {
	printerror(name,sourcecode);
	return 0;
	}

//memd+=memd&3; // align

//dumpdicc();
//dumpcode();
#ifdef DEBUG
fprintf(stderr," ok.\r\n");
fprintf(stderr,"inc:%d - words:%d - code:%dKb - data:%dKb\r\n\r\n",cntincludes,cntdicc,memc>>8,memd>>10)
#endif
freeinc();
free(sourcecode);
return -1;
}

	
//----------------------
/*--------RUNER--------*/
//----------------------

//---------------------------//
// TOS..DSTACK--> <--RSTACK  //
//---------------------------//
#define STACKSIZE 256
__int64 stack[STACKSIZE];

#ifdef DEBUG
void printstack(__int64 *R){
__int64 *RTOS=&stack[STACKSIZE-1];
while (RTOS>=R) {
	printf("%x ",*RTOS);
	RTOS--;
}
}

void printstackd(__int64 *T){
__int64 *TOS=stack;
while (TOS<=T) {
	printf("%lld ",*TOS);
	TOS++;
}
}
#endif

static void memset32(__uint32 *dest,__uint32 val, __uint32 count)
{ while (count--) *dest++ = val; }

static void memset64(__uint64 *dest,__uint64 val,__uint32 count)
{ while (count--) *dest++ = val; }

// run code, from adress "boot"
void runr3(int boot) 
{
static void* dispatch_table[] = {
&&L_FIN,&&L_LIT,&&L_ADR,&&L_CALL,&&L_VAR
,&&L_EX
,&&L_ZIF,&&L_UIF,&&L_PIF,&&L_NIF
,&&L_IFL,&&L_IFG,&&L_IFE,&&L_IFGE,&&L_IFLE,&&L_IFNE,&&L_IFAND,&&L_IFNAND,&&L_IFBT
,&&L_DUP,&&L_DROP,&&L_OVER,&&L_PICK2,&&L_PICK3,&&L_PICK4,&&L_SWAP,&&L_NIP
,&&L_ROT,&&L_MROT,&&L_DUP2,&&L_DROP2,&&L_DROP3,&&L_DROP4,&&L_OVER2,&&L_SWAP2
,&&L_TOR,&&L_RFROM,&&L_ERRE
,&&L_AND,&&L_OR,&&L_XOR,&&L_NAND
,&&L_ADD,&&L_SUB,&&L_MUL,&&L_DIV
,&&L_SHL,&&L_SHR,&&L_SHR0
,&&L_MOD,&&L_DIVMOD,&&L_MULDIV,&&L_MULSHR,&&L_CDIVSH
,&&L_NOT,&&L_NEG,&&L_ABS,&&L_CSQRT,&&L_CLZ,&&L_CTZ,&&L_MIN,&&L_MAX
,&&L_I2FP,&&L_F2FP,&&L_FP2I,&&L_FP2F
,&&L_FECH,&&L_CFECH,&&L_WFECH,&&L_DFECH
,&&L_FECHPLUS,&&L_CFECHPLUS,&&L_WFECHPLUS,&&L_DFECHPLUS
,&&L_STOR,&&L_CSTOR,&&L_WSTOR,&&L_DSTOR
,&&L_STOREPLUS,&&L_CSTOREPLUS,&&L_WSTOREPLUS,&&L_DSTOREPLUS
,&&L_INCSTOR,&&L_CINCSTOR,&&L_WINCSTOR,&&L_DINCSTOR
,&&L_TOA,&&L_ATO,&&L_AA
,&&L_AF,&&L_AS,&&L_AFA,&&L_ASA
,&&L_CAF,&&L_CAS,&&L_CAFA,&&L_CASA
,&&L_DAF,&&L_DAS,&&L_DAFA,&&L_DASA
,&&L_TOB,&&L_BTO,&&L_BA
,&&L_BF,&&L_BS,&&L_BFA,&&L_BSA
,&&L_CBF,&&L_CBS,&&L_CBFA,&&L_CBSA
,&&L_DBF,&&L_DBS,&&L_DBFA,&&L_DBSA
,&&L_SAVEAB,&&L_LOADBA
,&&L_MOVED,&&L_MOVEA,&&L_FILL
,&&L_CMOVED,&&L_CMOVEA,&&L_CFILL
,&&L_DMOVED,&&L_DMOVEA,&&L_DFILL
,&&L_MEM
,&&L_LOADLIB,&&L_GETPROCA
,&&L_SYSCALL0,&&L_SYSCALL1,&&L_SYSCALL2,&&L_SYSCALL3,&&L_SYSCALL4,&&L_SYSCALL5
,&&L_SYSCALL6,&&L_SYSCALL7,&&L_SYSCALL8,&&L_SYSCALL9,&&L_SYSCALL10
,&&L_JMP,&&L_JMPR,&&L_LIT2,&&L_LIT3,&&L_LITF	// internal
,&&L_AND1,&&L_OR1,&&L_XOR1,&&L_NAND1		// OPTIMIZATION WORD
,&&L_ADD1,&&L_SUB1,&&L_MUL1,&&L_DIV1
,&&L_SHL1,&&L_SHR1,&&L_SHR01
,&&L_MOD1,&&L_DIVMOD1,&&L_MULDIV1
,&&L_MULSHR1,&&L_CDIVSH1
,&&L_MULSHR2,&&L_CDIVSH2
,&&L_MULSHR3,&&L_CDIVSH3
,&&L_MIN1,&&L_MAX1
,&&L_IFL1,&&L_IFG1,&&L_IFE1,&&L_IFGE1,&&L_IFLE1,&&L_IFNE1,&&L_IFAND1,&&L_IFNAND1
,&&L_SHLR,&&L_SHLAR
,&&L_FECHa,&&L_CFECHa,&&L_WFECHa,&&L_DFECHa
,&&L_STORa,&&L_CSTORa,&&L_WSTORa,&&L_DSTORa
,&&L_FECH1,&&L_FECH2,&&L_FECH3
,&&L_CFECH1,&&L_CFECH2,&&L_CFECH3
,&&L_WFECH1,&&L_WFECH2,&&L_WFECH3
,&&L_DFECH1,&&L_DFECH2,&&L_DFECH3
,&&L_STOR1,&&L_STOR2,&&L_STOR3
,&&L_CSTOR1,&&L_CSTOR2,&&L_CSTOR3
,&&L_WSTOR1,&&L_WSTOR2,&&L_WSTOR3
,&&L_DSTOR1,&&L_DSTOR2,&&L_DSTOR3
,&&L_AA1,&&L_BA1

,&&L_AFECH,&&L_ACFECH,&&L_AWFECH,&&L_ADFECH
,&&L_AFECHPLUS,&&L_ACFECHPLUS,&&L_AWFECHPLUS,&&L_ADFECHPLUS
,&&L_ASTOR,&&L_ACSTOR,&&L_AWSTOR,&&L_ADSTOR
,&&L_ASTOREPLUS,&&L_ACSTOREPLUS,&&L_AWSTOREPLUS,&&L_ADSTOREPLUS
,&&L_AINCSTOR,&&L_ACINCSTOR,&&L_AWINCSTOR,&&L_ADINCSTOR

,&&L_VFECH,&&L_VCFECH,&&L_VWFECH,&&L_VDFECH
,&&L_VFECHPLUS,&&L_VCFECHPLUS,&&L_VWFECHPLUS,&&L_VDFECHPLUS
,&&L_VSTOR,&&L_VCSTOR,&&L_VWSTOR,&&L_VDSTOR
,&&L_VSTOREPLUS,&&L_VCSTOREPLUS,&&L_VWSTOREPLUS,&&L_VDSTOREPLUS
,&&L_VINCSTOR,&&L_VCINCSTOR,&&L_VWINCSTOR,&&L_VDINCSTOR
,&&L_DROPLIT,&&L_DROPVAR,&&L_ADDVAR,&&L_STOR0
    
};

#define NEXT op=memcode[ip++]; goto *dispatch_table[op&0xff]
	
#pragma GCC diagnostic ignored "-Wregister"
	
stack[STACKSIZE-1]=0;	
register __int64 TOS=0;
register __int64 *NOS=&stack[0];
register __int64 *RTOS=&stack[STACKSIZE-1];
register __int64 REGA=0;
register __int64 REGB=0;
register __int64 op=0;
register int ip=boot;

NEXT;
L_FIN:ip=*RTOS;RTOS++;if (ip==0) return;
	NEXT; 													// ;
L_LIT:NOS++;*NOS=TOS;TOS=op>>8;NEXT;					// LIT1
L_ADR:NOS++;*NOS=TOS;TOS=(__int64)&memdata[op>>8];NEXT;	// LIT adr
L_CALL:RTOS--;*RTOS=ip;ip=(unsigned int)op>>8;NEXT;		// CALL
L_VAR:NOS++;*NOS=TOS;TOS=*(__int64*)&memdata[op>>8];NEXT;// VAR
L_EX:RTOS--;*RTOS=ip;ip=TOS;TOS=*NOS;NOS--;NEXT;		//EX
L_ZIF:if (TOS!=0) {ip+=(op>>8);}; NEXT;//ZIF
L_UIF:if (TOS==0) {ip+=(op>>8);}; NEXT;//UIF
L_PIF:if (TOS<0) {ip+=(op>>8);}; NEXT;//PIF
L_NIF:if (TOS>=0) {ip+=(op>>8);}; NEXT;//NIF
L_IFL:if (TOS<=*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;NEXT;//IFL
L_IFG:if (TOS>=*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;NEXT;//IFG
L_IFE:if (TOS!=*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;NEXT;//IFN	
L_IFGE:if (TOS>*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;NEXT;//IFGE
L_IFLE:if (TOS<*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;NEXT;//IFLE
L_IFNE:if (TOS==*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;NEXT;//IFNO
L_IFAND:if (!(TOS&*NOS)) {ip+=(op>>8);} TOS=*NOS;NOS--;NEXT;//IFNA
L_IFNAND:if (TOS&*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;NEXT;//IFAN
L_IFBT:if ((__uint64)(*(NOS-1)-*NOS)>(__uint64)(TOS-(*NOS))){ip+=(op>>8);} TOS=*(NOS-1);NOS-=2;NEXT;
L_DUP:NOS++;*NOS=TOS;NEXT;				//DUP
L_DROP:TOS=*NOS;NOS--;NEXT;				//DROP
L_OVER:NOS++;*NOS=TOS;TOS=*(NOS-1);NEXT;	//OVER
L_PICK2:NOS++;*NOS=TOS;TOS=*(NOS-2);NEXT;//PICK2
L_PICK3:NOS++;*NOS=TOS;TOS=*(NOS-3);NEXT;//PICK3
L_PICK4:NOS++;*NOS=TOS;TOS=*(NOS-4);NEXT;//PICK4
L_SWAP:op=*NOS;*NOS=TOS;TOS=op;NEXT;		//SWAP
L_NIP:NOS--;NEXT; 						//NIP
L_ROT:op=TOS;TOS=*(NOS-1);*(NOS-1)=*NOS;*NOS=op;NEXT;	//ROT
L_MROT:op=TOS;TOS=*(NOS);*NOS=*(NOS-1);*(NOS-1)=op;NEXT;	//-ROT
L_DUP2:op=*NOS;NOS++;*NOS=TOS;NOS++;*NOS=op;NEXT;//DUP2
L_DROP2:NOS--;TOS=*NOS;NOS--;NEXT;				//DROP2
L_DROP3:NOS-=2;TOS=*NOS;NOS--;NEXT;				//DROP3
L_DROP4:NOS-=3;TOS=*NOS;NOS--;NEXT;				//DROP4
L_OVER2:NOS++;*NOS=TOS;TOS=*(NOS-3);NOS++;*NOS=TOS;TOS=*(NOS-3);NEXT;	//OVER2
L_SWAP2:op=*NOS;*NOS=*(NOS-2);*(NOS-2)=op;op=TOS;TOS=*(NOS-1);*(NOS-1)=op;NEXT;	//SWAP2
L_TOR:RTOS--;*RTOS=TOS;TOS=*NOS;NOS--;NEXT;	//>r
L_RFROM:NOS++;*NOS=TOS;TOS=*RTOS;RTOS++;NEXT;	//r>
L_ERRE:NOS++;*NOS=TOS;TOS=*RTOS;NEXT;			//r@
L_AND:TOS&=*NOS;NOS--;NEXT;					//AND
L_OR:TOS|=*NOS;NOS--;NEXT;					//OR
L_XOR:TOS^=*NOS;NOS--;NEXT;					//XOR
L_NAND:TOS=(~TOS)&(*NOS);NOS--;NEXT;		//NAND
L_ADD:TOS=*NOS+TOS;NOS--;NEXT;				//SUMA
L_SUB:TOS=*NOS-TOS;NOS--;NEXT;				//RESTA
L_MUL:TOS=*NOS*TOS;NOS--;NEXT;				//MUL
L_DIV:TOS=(*NOS/TOS);NOS--;NEXT;			//DIV
L_SHL:TOS=*NOS<<TOS;NOS--;NEXT;				//SAl
L_SHR:TOS=*NOS>>TOS;NOS--;NEXT;				//SAR
L_SHR0:TOS=((__uint64)*NOS)>>TOS;NOS--;NEXT;	//SHR
L_MOD:TOS=*NOS%TOS;NOS--;NEXT;					//MOD
L_DIVMOD:op=*NOS;*NOS=op/TOS;TOS=op%TOS;NEXT;	//DIVMOD
L_MULDIV:TOS=((__int128)(*(NOS-1))*(*NOS)/TOS);NOS-=2;NEXT;	//MULDIV
L_MULSHR:TOS=(__int64)(((__int128)(*(NOS-1))*(*NOS))>>TOS); NOS -= 2; NEXT;//MULSHR
L_CDIVSH:TOS=(__int64)(((__int128)(*(NOS-1))<<TOS)/(*NOS));NOS-=2;NEXT;//CDIVSH
L_NOT:TOS=~TOS;NEXT;							//NOT
L_NEG:TOS=-TOS;NEXT;					//NEG
L_ABS:if(TOS<0)TOS=-TOS;NEXT;			//ABS
L_CSQRT:TOS=isqrt(TOS);NEXT;			//CSQRT
L_CLZ:TOS=iclz(TOS);NEXT;				//CLZ
L_CTZ:TOS=ictz(TOS);NEXT;
L_I2FP:TOS=tofloat(TOS,150);NEXT;
L_F2FP:TOS=tofloat(TOS,134);NEXT;
L_FP2I:TOS=fromfloat(TOS,0);NEXT;
L_FP2F:TOS=fromfloat(TOS,16);NEXT;
L_MIN:if(*NOS<TOS)TOS=*NOS;NOS--;NEXT;
L_MAX:if(*NOS>TOS)TOS=*NOS;NOS--;NEXT;
L_FECH:TOS=*(__int64*)TOS;NEXT;		//@
L_CFECH:TOS=*(char*)TOS;NEXT;		//C@
L_WFECH:TOS=*(__int16*)TOS;NEXT;	//W@
L_DFECH:TOS=*(__int32*)TOS;NEXT;	//D@
L_FECHPLUS:NOS++;*NOS=TOS+8;TOS=*(__int64*)TOS;NEXT;//@+
L_CFECHPLUS:NOS++;*NOS=TOS+1;TOS=*(char*)TOS;NEXT;// C@+
L_WFECHPLUS:NOS++;*NOS=TOS+2;TOS=*(__int16*)TOS;NEXT;//W@+			
L_DFECHPLUS:NOS++;*NOS=TOS+4;TOS=*(__int32*)TOS;NEXT;//D@+		
L_STOR:*(__int64*)TOS=(__int64)*NOS;NOS--;TOS=*NOS;NOS--;NEXT;// !
L_CSTOR:*(char*)TOS=(char)*NOS;NOS--;TOS=*NOS;NOS--;NEXT;//C!
L_WSTOR:*(__int16*)TOS=*NOS;NOS--;TOS=*NOS;NOS--;NEXT;//W!		
L_DSTOR:*(__int32*)TOS=*NOS;NOS--;TOS=*NOS;NOS--;NEXT;//D!
L_STOREPLUS:*(__int64*)TOS=*NOS;NOS--;TOS+=8;NEXT;// !+
L_CSTOREPLUS:*(char*)TOS=*NOS;NOS--;TOS++;NEXT;//C!+
L_WSTOREPLUS:*(__int16*)TOS=*NOS;NOS--;TOS+=2;NEXT;//W!+	
L_DSTOREPLUS:*(__int32*)TOS=*NOS;NOS--;TOS+=4;NEXT;//D!+
L_INCSTOR:*(__int64*)TOS+=*NOS;NOS--;TOS=*NOS;NOS--;NEXT;//+!
L_CINCSTOR:*(char*)TOS+=*NOS;NOS--;TOS=*NOS;NOS--;NEXT;//C+!
L_WINCSTOR:*(__int16*)TOS+=*NOS;NOS--;TOS=*NOS;NOS--;NEXT;//W+!	
L_DINCSTOR:*(__int32*)TOS+=*NOS;NOS--;TOS=*NOS;NOS--;NEXT;//D+!
L_TOA:REGA=TOS;TOS=*NOS;NOS--;NEXT; //>A
L_ATO:NOS++;*NOS=TOS;TOS=REGA;NEXT; //A> 
L_AA:REGA+=TOS;TOS=*NOS;NOS--;NEXT;//A+ 	
L_AF:NOS++;*NOS=TOS;TOS=*(__int64*)REGA;NEXT;//A@
L_AS:*(__int64*)REGA=TOS;TOS=*NOS;NOS--;NEXT;//A! 
L_AFA:NOS++;*NOS=TOS;TOS=*(__int64*)REGA;REGA+=8;NEXT;//A@+ 
L_ASA:*(__int64*)REGA=TOS;TOS=*NOS;NOS--;REGA+=8;NEXT;//A!+
L_CAF:NOS++;*NOS=TOS;TOS=*(char*)REGA;NEXT;//cA@
L_CAS:*(char*)REGA=TOS;TOS=*NOS;NOS--;NEXT;//cA! 
L_CAFA:NOS++;*NOS=TOS;TOS=*(char*)REGA;REGA++;NEXT;//cA@+ 
L_CASA:*(char*)REGA=TOS;TOS=*NOS;NOS--;REGA++;NEXT;//cA!+
L_DAF:NOS++;*NOS=TOS;TOS=*(__int32*)REGA;NEXT;//dA@
L_DAS:*(__int32*)REGA=TOS;TOS=*NOS;NOS--;NEXT;//dA! 
L_DAFA:NOS++;*NOS=TOS;TOS=*(__int32*)REGA;REGA+=4;NEXT;//dA@+ 
L_DASA:*(__int32*)REGA=TOS;TOS=*NOS;NOS--;REGA+=4;NEXT;//dA!+
L_TOB:REGB=TOS;TOS=*NOS;NOS--;NEXT; //>B
L_BTO:NOS++;*NOS=TOS;TOS=REGB;NEXT; //B> 
L_BA:REGB+=TOS;TOS=*NOS;NOS--;NEXT;//B+ 
L_BF:NOS++;*NOS=TOS;TOS=*(__int64*)REGB;NEXT;//B@
L_BS:*(__int64*)REGB=TOS;TOS=*NOS;NOS--;NEXT;//B! 
L_BFA:NOS++;*NOS=TOS;TOS=*(__int64*)REGB;REGB+=8;NEXT;//B@+ 
L_BSA:*(__int64*)REGB=TOS;TOS=*NOS;NOS--;REGB+=8;NEXT;//B!+
L_CBF:NOS++;*NOS=TOS;TOS=*(char*)REGB;NEXT;//cB@
L_CBS:*(char*)REGB=TOS;TOS=*NOS;NOS--;NEXT;//cB! 
L_CBFA:NOS++;*NOS=TOS;TOS=*(char*)REGB;REGB++;NEXT;//cB@+ 
L_CBSA:*(char*)REGB=TOS;TOS=*NOS;NOS--;REGB++;NEXT;//cB!+
L_DBF:NOS++;*NOS=TOS;TOS=*(__int32*)REGB;NEXT;//dB@
L_DBS:*(__int32*)REGB=TOS;TOS=*NOS;NOS--;NEXT;//dB! 
L_DBFA:NOS++;*NOS=TOS;TOS=*(__int32*)REGB;REGB+=4;NEXT;//dB@+ 
L_DBSA:*(__int32*)REGB=TOS;TOS=*NOS;NOS--;REGB+=4;NEXT;//dB!+
L_SAVEAB:RTOS--;*RTOS=REGA;RTOS--;*RTOS=REGB;NEXT;// ab[
L_LOADBA:REGB=*RTOS;RTOS++;REGA=*RTOS;RTOS++;NEXT;// ]ba

L_MOVED://QMOVE 
//		W=(unsigned __int64)*(NOS-1);op=(unsigned __int64)*NOS;
//		while (TOS--) { *(unsigned __int64*)W=*(unsigned __int64*)op;W+=8;op+=8; }
	memcpy((void*)*(NOS-1),(void*)*NOS,TOS<<3);	
	NOS-=2;TOS=*NOS;NOS--;NEXT;
L_MOVEA://MOVE> 
//		W=(unsigned __int64)*(NOS-1)+(TOS<<3);op=(unsigned __int64)*NOS+(TOS<<3);
//		while (TOS--) { W-=8;op-=8;*(unsigned __int64*)W=*(unsigned __int64*)op; }
	memmove((void*)*(NOS-1),(void*)*NOS,TOS<<3);		
	NOS-=2;TOS=*NOS;NOS--;NEXT;
L_FILL://QFILL
//		W=(unsigned __int64)*(NOS-1);op=*NOS;while (TOS--) { *(unsigned __int64*)W=op;W+=8; }
	memset64((__uint64*)*(NOS-1),*NOS,TOS);		
	NOS-=2;TOS=*NOS;NOS--;NEXT;

L_CMOVED://CMOVE 
//		W=(__int64)*(NOS-1);op=(__int64)*NOS;
//		while (TOS--) { *(char*)W=*(char*)op;W++;op++; }
	memcpy((void*)*(NOS-1),(void*)*NOS,TOS);
	NOS-=2;TOS=*NOS;NOS--;NEXT;
L_CMOVEA://CMOVE> 
//		W=(__int64)*(NOS-1)+TOS;op=(__int64)*NOS+TOS;
//		while (TOS--) { W--;op--;*(char*)W=*(char*)op; }
	memmove((void*)*(NOS-1),(void*)*NOS,TOS);
	NOS-=2;TOS=*NOS;NOS--;NEXT;
L_CFILL://CFILL
//		W=(__int64)*(NOS-1);op=*NOS;while (TOS--) { *(char*)W=op;W++; }
	memset((void*)*(NOS-1),*NOS,TOS);
	NOS-=2;TOS=*NOS;NOS--;NEXT;

L_DMOVED://MOVE 
//		W=(__int64)*(NOS-1);op=(__int64)*NOS;
//		while (TOS--) { *(int*)W=*(int*)op;W+=4;op+=4; }
	memcpy((void*)*(NOS-1),(void*)*NOS,TOS<<2);
	NOS-=2;TOS=*NOS;NOS--;NEXT;
L_DMOVEA://MOVE> 
//		W=(__int64)*(NOS-1)+(TOS<<2);op=(__int64)(*NOS)+(TOS<<2);
//		while (TOS--) { W-=4;op-=4;*(int*)W=*(int*)op; }
	memmove((void*)*(NOS-1),(void*)*NOS,TOS<<2);
	NOS-=2;TOS=*NOS;NOS--;NEXT;
L_DFILL://FILL
//		W=*(NOS-1);op=*NOS;while (TOS--) { *(int*)W=op;W+=4; }
	memset32((__uint32*)*(NOS-1),*NOS,TOS);
	NOS-=2;TOS=*NOS;NOS--;NEXT;
L_MEM://"MEM"
	NOS++;*NOS=TOS;TOS=(__int64)&memdata[memd];NEXT;

#if defined(__linux__) || defined(__APPLE__) || defined(__HAIKU__)
L_LOADLIB: // "" -- hmo
	TOS=(__int64)dlopen((char*)TOS,RTLD_NOW);NEXT; //RTLD_LAZY 1 RTLD_NOW 2
L_GETPROCA: // hmo "" -- ad		
	TOS=(__int64)dlsym((void*)*NOS,(char*)TOS);NOS--;NEXT;
#else	// WINDOWS
L_LOADLIB: // "" -- hmo
	TOS=(__int64)LoadLibraryA((char*)TOS);NEXT;
L_GETPROCA: // hmo "" -- ad
	TOS=(__int64)GetProcAddress((HMODULE)*NOS,(char*)TOS);NOS--;NEXT;
#endif
	 
L_SYSCALL0: // adr -- rs
	op=*(__int64*)&memdata[op>>8];
	NOS++;*NOS=TOS;TOS=(__int64)(* (__int64(*)())op)();NEXT;
L_SYSCALL1: // a0 adr -- rs 
	op=*(__int64*)&memdata[op>>8];
	TOS=(__int64)(* (__int64(*)(__int64))op)(TOS);NEXT;
L_SYSCALL2: // a0 adr -- rs 
	op=*(__int64*)&memdata[op>>8];
	TOS=(__int64)(* (__int64(*)(__int64,__int64))op)(*NOS,TOS);NOS--;NEXT;
L_SYSCALL3: // a1 a0 adr -- rs 
	op=*(__int64*)&memdata[op>>8];
	TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64))op)(*(NOS-1),*NOS,TOS);NOS-=2;NEXT;
L_SYSCALL4: // a1 a0 adr -- rs 
	op=*(__int64*)&memdata[op>>8];
	TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64))op)(*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=3;NEXT;
L_SYSCALL5: // a1 a0 adr -- rs 
	op=*(__int64*)&memdata[op>>8];
	TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64))op)(*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=4;NEXT;
L_SYSCALL6: // a1 a0 adr -- rs 
	op=*(__int64*)&memdata[op>>8];
	TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64,__int64))op)(*(NOS-4),*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=5;NEXT;
L_SYSCALL7: // a1 a0 adr -- rs 
	op=*(__int64*)&memdata[op>>8];
	TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64,__int64,__int64))op)(*(NOS-5),*(NOS-4),*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=6;NEXT;
L_SYSCALL8: // a1 a0 adr -- rs 
	op=*(__int64*)&memdata[op>>8];
	TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64))op)(*(NOS-6),*(NOS-5),*(NOS-4),*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=7;NEXT;
L_SYSCALL9: // a1 a0 adr -- rs 
	op=*(__int64*)&memdata[op>>8];
	TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64))op)(*(NOS-7),*(NOS-6),*(NOS-5),*(NOS-4),*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=8;NEXT;
L_SYSCALL10: // a1 a0 adr -- rs 
	op=*(__int64*)&memdata[op>>8];
	TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64))op)(*(NOS-8),*(NOS-7),*(NOS-6),*(NOS-5),*(NOS-4),*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=9;NEXT;
//	L_ENDWORD: NEXT;
//----------------- ONLY INTERNAL
L_JMP:ip=(op>>8);NEXT;//JMP							// JMP
L_JMPR:ip+=(op>>8);NEXT;//JMP						// JMPR	
L_LIT2:TOS=(TOS&0xffffff)|((op>>8)<<24);NEXT;		// LIT ....xxxxxxaaaaaa
L_LIT3:TOS=(TOS&0xffffffffffff)|((op>>8)<<48);NEXT;	// LIT xxxx......aaaaaa	
L_LITF:NOS++;*NOS=TOS;TOS=*(__int64*)(&memcode[ip]);ip+=2;NEXT; // insegure for optimization
//----------------- OPTIMIZED WORD
L_AND1:TOS&=op>>8;NEXT;
L_OR1:TOS|=op>>8;NEXT;
L_XOR1:TOS^=op>>8;NEXT;
L_NAND1:TOS&=~(op>>8);NEXT;
L_ADD1:TOS+=op>>8;NEXT;
L_SUB1:TOS-=op>>8;NEXT;
L_MUL1:TOS*=op>>8;NEXT;
L_DIV1:TOS/=op>>8;NEXT;
L_SHL1:TOS<<=op>>8;NEXT;
L_SHR1:TOS>>=op>>8;NEXT;
L_SHR01:TOS=(__uint64)TOS>>(op>>8);NEXT;
L_MOD1:TOS=TOS%(op>>8);NEXT;
L_DIVMOD1:op>>=8;NOS++;*NOS=TOS/op;TOS=TOS%op;NEXT;	//DIVMOD

L_MULDIV1:op>>=8;TOS=(__int128)(*NOS)*TOS/op;NOS--;NEXT;	//MULDIV
L_MULSHR1:op>>=8;TOS=((__int128)(*NOS)*TOS)>>op;NOS--;NEXT;	//MULSHR
L_CDIVSH1:op>>=8;TOS=((__int128)(*NOS)<<op)/TOS;NOS--;NEXT;	//CDIVSH
L_MULSHR2:op>>=8;TOS=((__int128)TOS*op)>>16;NEXT;	//MULSHR .. 234 16 *>>
L_CDIVSH2:op>>=8;TOS=((__int128)TOS << 16)/op;NEXT;	//CDIVSH ... 23 16 <</
L_MULSHR3:TOS=((__int128)(*NOS)*TOS)>>16;NOS--;NEXT;	//MULSHR .. XX 16 *>>
L_CDIVSH3:TOS=((__int128)(*NOS)<<16)/TOS; NOS--; NEXT; //CDIVSH .. XX 16 <</	

L_IFL1:if ((op>>16)<=TOS) ip+=(op<<48>>56);NEXT;	//IFL <<32>>49
L_IFG1:if ((op>>16)>=TOS) ip+=(op<<48>>56);NEXT;	//IFG
L_IFE1:if ((op>>16)!=TOS) ip+=(op<<48>>56);NEXT;	//IFN
L_IFGE1:if ((op>>16)>TOS) ip+=(op<<48>>56);NEXT;	//IFGE
L_IFLE1:if ((op>>16)<TOS) ip+=(op<<48>>56);NEXT;	//IFLE
L_IFNE1:if ((op>>16)==TOS) ip+=(op<<48>>56);NEXT;//IFNO
L_IFAND1:if (!((op>>16)&TOS)) ip+=(op<<48>>56);NEXT;//IFNA
L_IFNAND1:if ((op>>16)&TOS) ip+=(op<<48>>56);NEXT;//IFAN
// signed and unsigned transformation
L_SHLR:TOS=(TOS<<((op>>8)&0xff))>>(op>>16);NEXT; // SHLR  ( << >>) extend sign
L_SHLAR:TOS=(TOS>>((op>>8)&0x3f))&((unsigned)op>>14);NEXT; // SHRAND  (>> and) unsigned
// cte + @ c@ w@ d@ 
L_FECHa:TOS=*(__int64*)(TOS+(op>>8));NEXT;//+ @
L_CFECHa:TOS=*(char*)(TOS+(op>>8));NEXT;//+C@
L_WFECHa:TOS=*(__int16*)(TOS+(op>>8));NEXT;//+W@
L_DFECHa:TOS=*(__int32*)(TOS+(op>>8));NEXT;//+D@
// cte + ! c! w! d!
L_STORa:*(__int64*)(TOS+(op>>8))=*NOS;TOS=*(NOS-1);NOS-=2;NEXT;// + !
L_CSTORa:*(char*)(TOS+(op>>8))=*NOS;TOS=*(NOS-1);NOS-=2;NEXT;//+ C!
L_WSTORa:*(__int16*)(TOS+(op>>8))=*NOS;TOS=*(NOS-1);NOS-=2;NEXT;//+ W!
L_DSTORa:*(__int32*)(TOS+(op>>8))=*NOS;TOS=*(NOS-1);NOS-=2;NEXT;//+ D!
// 1|2|3 << + @ c@ w@ d@ 
L_FECH1:TOS=*(__int64*)((TOS<<1)+(*NOS));NOS--;NEXT;//1<<+@
L_FECH2:TOS=*(__int64*)((TOS<<2)+(*NOS));NOS--;NEXT;//2<<+@
L_FECH3:TOS=*(__int64*)((TOS<<3)+(*NOS));NOS--;NEXT;//3<<+@
L_CFECH1:TOS=*(char*)((TOS<<1)+(*NOS));NOS--;NEXT;//1<<+C@
L_CFECH2:TOS=*(char*)((TOS<<2)+(*NOS));NOS--;NEXT;//2<<+C@
L_CFECH3:TOS=*(char*)((TOS<<3)+(*NOS));NOS--;NEXT;//3<<+C@
L_WFECH1:TOS=*(__int16*)((TOS<<1)+(*NOS));NOS--;NEXT;//1<<+W@
L_WFECH2:TOS=*(__int16*)((TOS<<2)+(*NOS));NOS--;NEXT;//2<<+W@
L_WFECH3:TOS=*(__int16*)((TOS<<3)+(*NOS));NOS--;NEXT;//3<<+W@
L_DFECH1:TOS=*(__int32*)((TOS<<1)+(*NOS));NOS--;NEXT;//1<<+D@
L_DFECH2:TOS=*(__int32*)((TOS<<2)+(*NOS));NOS--;NEXT;//2<<+D@
L_DFECH3:TOS=*(__int32*)((TOS<<3)+(*NOS));NOS--;NEXT;//3<<+D@
// 1|2|3 << + ! c! w! d!
L_STOR1:*(__int64*)((TOS<<1)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;// 1<<+!
L_STOR2:*(__int64*)((TOS<<2)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;// 2<<+!
L_STOR3:*(__int64*)((TOS<<3)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;// 3<<+!
L_CSTOR1:*(char*)((TOS<<1)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;//1<<+C!
L_CSTOR2:*(char*)((TOS<<2)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;//2<<+C!
L_CSTOR3:*(char*)((TOS<<3)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;//3<<+C!
L_WSTOR1:*(__int16*)((TOS<<1)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;//1<<+W!
L_WSTOR2:*(__int16*)((TOS<<2)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;//2<<+W!
L_WSTOR3:*(__int16*)((TOS<<3)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;//3<<+W!
L_DSTOR1:*(__int32*)((TOS<<1)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;//1<<+D!
L_DSTOR2:*(__int32*)((TOS<<2)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;//2<<+D!
L_DSTOR3:*(__int32*)((TOS<<3)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;NEXT;//3<<+D!
L_AA1:REGA+=(op>>8);NEXT;//LIT A+ 	
L_BA1:REGB+=(op>>8);NEXT;//LIT B+ 	
L_MIN1:{__int64 k=(int)op>>8;if(k<TOS)TOS=k;}NEXT;
L_MAX1:{__int64 k=(int)op>>8;if(k>TOS)TOS=k;}NEXT;

//(__int64)&memdata[op>>8]
// 'var MEM	
L_AFECH: NOS++;*NOS=TOS;TOS=*(__int64*)&memdata[op>>8];NEXT;	//@
L_ACFECH:NOS++;*NOS=TOS;TOS=*(char*)&memdata[op>>8];NEXT;		//C@
L_AWFECH:NOS++;*NOS=TOS;TOS=*(__int16*)&memdata[op>>8];NEXT;	//W@
L_ADFECH:NOS++;*NOS=TOS;TOS=*(__int32*)&memdata[op>>8];NEXT;	//D@

L_AFECHPLUS: op=(__int64)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+8;TOS=*(__int64*)op;NEXT;//@+
L_ACFECHPLUS:op=(__int64)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+1;TOS=*(char*)op;NEXT;// C@+
L_AWFECHPLUS:op=(__int64)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+2;TOS=*(__int16*)op;NEXT;//W@+			
L_ADFECHPLUS:op=(__int64)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+4;TOS=*(__int32*)op;NEXT;//D@+		

L_ASTOR: *(__int64*)&memdata[op>>8]=TOS;TOS=*NOS;NOS--;NEXT;// !
L_ACSTOR:*(char*)&memdata[op>>8]=TOS;TOS=*NOS;NOS--;NEXT;//C!
L_AWSTOR:*(__int16*)&memdata[op>>8]=TOS;TOS=*NOS;NOS--;NEXT;//W!		
L_ADSTOR:*(__int32*)&memdata[op>>8]=TOS;TOS=*NOS;NOS--;NEXT;//D!

L_ASTOREPLUS: op=(__int64)&memdata[op>>8];*(__int64*)op=TOS;TOS=op+8;NEXT;// !+
L_ACSTOREPLUS:op=(__int64)&memdata[op>>8];*(char*)op=TOS;TOS=op+1;NEXT;//C!+
L_AWSTOREPLUS:op=(__int64)&memdata[op>>8];*(__int16*)op=TOS;TOS=op+2;NEXT;//W!+	
L_ADSTOREPLUS:op=(__int64)&memdata[op>>8];*(__int32*)op=TOS;TOS=op+4;NEXT;//D!+

L_AINCSTOR: *(__int64*)&memdata[op>>8]+=TOS;TOS=*NOS;NOS--;NEXT;//+!
L_ACINCSTOR:*(char*)&memdata[op>>8]+=TOS;TOS=*NOS;NOS--;NEXT;//C+!
L_AWINCSTOR:*(__int16*)&memdata[op>>8]+=TOS;TOS=*NOS;NOS--;NEXT;//W+!	
L_ADINCSTOR:*(__int32*)&memdata[op>>8]+=TOS;TOS=*NOS;NOS--;NEXT;//D+!
// var MEM
//*(__int64*)&memdata[op>>8]
L_VFECH: op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;TOS=*(__int64*)op;NEXT;	//@
L_VCFECH:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;TOS=*(char*)op;NEXT;		//C@
L_VWFECH:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;TOS=*(__int16*)op;NEXT;	//W@
L_VDFECH:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;TOS=*(__int32*)op;NEXT;	//D@

L_VFECHPLUS: op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+8;TOS=*(__int64*)op;NEXT;//@+
L_VCFECHPLUS:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+1;TOS=*(char*)op;NEXT;// C@+
L_VWFECHPLUS:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+2;TOS=*(__int16*)op;NEXT;//W@+			
L_VDFECHPLUS:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+4;TOS=*(__int32*)op;NEXT;//D@+		

L_VSTOR: op=*(__int64*)&memdata[op>>8];*(__int64*)op=TOS;TOS=*NOS;NOS--;NEXT;// !
L_VCSTOR:op=*(__int64*)&memdata[op>>8];*(char*)op=TOS;TOS=*NOS;NOS--;NEXT;//C!
L_VWSTOR:op=*(__int64*)&memdata[op>>8];*(__int16*)op=TOS;TOS=*NOS;NOS--;NEXT;//W!		
L_VDSTOR:op=*(__int64*)&memdata[op>>8];*(__int32*)op=TOS;TOS=*NOS;NOS--;NEXT;//D!

L_VSTOREPLUS: op=*(__int64*)&memdata[op>>8];*(__int64*)op=TOS;TOS=op+8;NEXT;// !+
L_VCSTOREPLUS:op=*(__int64*)&memdata[op>>8];*(char*)op=TOS;TOS=op+1;NEXT;//C!+
L_VWSTOREPLUS:op=*(__int64*)&memdata[op>>8];*(__int16*)op=TOS;TOS=op+2;NEXT;//W!+	
L_VDSTOREPLUS:op=*(__int64*)&memdata[op>>8];*(__int32*)op=TOS;TOS=op+4;NEXT;//D!+

L_VINCSTOR: op=*(__int64*)&memdata[op>>8];*(__int64*)op+=TOS;TOS=*NOS;NOS--;NEXT;//+!
L_VCINCSTOR:op=*(__int64*)&memdata[op>>8];*(char*)op+=TOS;TOS=*NOS;NOS--;NEXT;//C+!
L_VWINCSTOR:op=*(__int64*)&memdata[op>>8];*(__int16*)op+=TOS;TOS=*NOS;NOS--;NEXT;//W+!	
L_VDINCSTOR:op=*(__int64*)&memdata[op>>8];*(__int32*)op+=TOS;TOS=*NOS;NOS--;NEXT;//D+!
// superinstructions
L_DROPLIT:TOS=op>>8;NEXT;
L_DROPVAR:TOS=*(__int64*)&memdata[op>>8];NEXT;
L_ADDVAR:TOS+=*(__int64*)&memdata[op>>8];NEXT;
L_STOR0:*(__int64*)&memdata[op>>8]=0;NEXT;
}

//----------------------
/*---TERMINAL STATE-----*/
//----------------------
// console.r3 changes the terminal (raw mode, mouse, alternate screen...). Whatever way the process ends,
// the terminal has to go back to the state it had at start. atexit() only covers exit() or the end of main:
// a crash of the vm, kill, hangup or broken pipe end the process without it.
// terminit() has to be the first call of main(). Everything here is outside of the vm and its runner.
#include <signal.h>

// harmless if they were not active: mouse off, leave alternate screen, scroll region, attributes, cursor shape and visible
static const char termseq[]="\x1b[?1003l\x1b[?1006l\x1b[?1049l\x1b[r\x1b[0m\x1b[0 q\x1b[?25h";

#if defined(__linux__) || defined(__APPLE__) || defined(__HAIKU__)
#include <termios.h>

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif

// The vm does not check its stacks (stack[256]) nor the addresses it reads and writes, and a program with a bug
// can overwrite any global. So the original termios is not kept in a global: it is in a page that is
// read only after the start, at the beginning of the memory of the signal stack. The kernel keeps where that
// stack is (sigaltstack), a program can not change it by mistake.
// sigaltstack is per thread: a thread without it (a library thread, exit() from another thread) uses termgl.
#define TERMPAGE 16384			// state (read only), then the stack of the handlers
#define TERMSTACK 65536
#define TERMMAGIC 0x7e57a7e1

struct termstate { unsigned int magic; struct termios t; };

static const struct termstate *termgl=NULL;

static const struct termstate *termget(void)
{
stack_t st;
const struct termstate *ts;
if (sigaltstack(NULL,&st)==0 && st.ss_sp!=NULL && st.ss_size==TERMSTACK) {
	ts=(const struct termstate*)((char*)st.ss_sp-TERMPAGE);
	if (ts->magic==TERMMAGIC) return ts;
	}
ts=termgl;
return (ts && ts->magic==TERMMAGIC)?ts:NULL;
}

static int termsame(const struct termios *a,const struct termios *b)
{
return a->c_iflag==b->c_iflag && a->c_oflag==b->c_oflag && a->c_cflag==b->c_cflag && a->c_lflag==b->c_lflag
	&& a->c_cc[VMIN]==b->c_cc[VMIN] && a->c_cc[VTIME]==b->c_cc[VTIME];
}

// only async-signal-safe calls, it is also called from the signal handler
static void termreset(void)
{
struct termios cur;
const struct termstate *ts=termget();
if (!ts) return;
if (tcgetattr(STDIN_FILENO,&cur)!=0) return;			// stdin is not a terminal (anymore)
if (termsame(&cur,&ts->t)) return;						// nothing changed
pid_t fg=tcgetpgrp(STDIN_FILENO);
if (fg>0 && fg!=getpgrp()) return;						// background job: tcsetattr would stop it (SIGTTOU); fg<0: not our controlling terminal, go on
if (tcgetattr(STDOUT_FILENO,&cur)==0) {					// the visible state too, if the output is the terminal
	ssize_t r=write(STDOUT_FILENO,termseq,sizeof(termseq)-1);(void)r;
	}
tcsetattr(STDIN_FILENO,TCSANOW,&ts->t);					// TCSANOW: it never waits
}

// normal exit: the output buffered by the vm goes first, so it can not come after the restore
static void termatexit(void) { fflush(stdout); termreset(); }

// restore, then die with the same signal (same exit status and core)
static void termsig(int sig)
{
termreset();
raise(sig);		// the handler is reset (SA_RESETHAND): it is delivered when this returns
}

// the handlers of termsig for the signals that end the process (the ones that are ignored stay ignored)
static void termsignals(void)
{
static const int sigs[]={SIGSEGV,SIGBUS,SIGFPE,SIGILL,SIGABRT,SIGTERM,SIGHUP,SIGINT,SIGQUIT,SIGPIPE};
struct sigaction sa,old;
memset(&sa,0,sizeof(sa));
sa.sa_handler=termsig;
sigemptyset(&sa.sa_mask);
sa.sa_flags=SA_RESETHAND|SA_ONSTACK;
for (unsigned i=0;i<sizeof(sigs)/sizeof(sigs[0]);i++) {
	if (sigaction(sigs[i],NULL,&old)==0 && old.sa_handler==SIG_IGN) continue;
	sigaction(sigs[i],&sa,NULL);
	}
}

void terminit(void)
{
struct termios t;
if (tcgetattr(STDIN_FILENO,&t)!=0) return;				// no terminal, nothing to protect
char *mem=(char*)mmap(NULL,TERMPAGE+TERMSTACK,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
if (mem==(char*)MAP_FAILED) return;
struct termstate *ts=(struct termstate*)mem;
ts->magic=TERMMAGIC;ts->t=t;
mprotect(mem,TERMPAGE,PROT_READ);						// from here the state can not be written
termgl=ts;
stack_t ss;
ss.ss_sp=mem+TERMPAGE;ss.ss_size=TERMSTACK;ss.ss_flags=0;
sigaltstack(&ss,NULL);									// if it fails the handlers run on the normal stack
atexit(termatexit);
termsignals();
}

#else	// _WIN32

// The console modes belong to the console window, not to the process: whatever r3.exe leaves changed
// (VT input, mouse input, quick edit off, code page 65001) stays in the cmd or powershell that started it.
// NOT COMPILED NOR TESTED on windows.
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

static DWORD winmode[2];		// 0 input, 1 output
static int winok[2];			// the handle is a console and its mode was saved
static UINT wincp[2];
static int wincps=0;

static void termreset(void)
{
HANDLE hi=GetStdHandle(STD_INPUT_HANDLE),ho=GetStdHandle(STD_OUTPUT_HANDLE);
DWORD ci,co,w;
int changed=0;
if (winok[0] && GetConsoleMode(hi,&ci) && ci!=winmode[0]) changed=1;
if (winok[1] && GetConsoleMode(ho,&co) && co!=winmode[1]) changed=1;
// the visible state first, while the vt output is still on
if (changed && winok[1] && GetConsoleMode(ho,&co) && (co&ENABLE_VIRTUAL_TERMINAL_PROCESSING))
	WriteFile(ho,termseq,sizeof(termseq)-1,&w,NULL);
if (winok[0]) SetConsoleMode(hi,winmode[0]);
if (winok[1]) SetConsoleMode(ho,winmode[1]);
if (wincps) { SetConsoleCP(wincp[0]);SetConsoleOutputCP(wincp[1]); }
}

static void termatexit(void) { fflush(stdout); termreset(); }

// ctrl+c, ctrl+break, closing the window, logoff, shutdown: FALSE = the default handler goes on and ends the process
static BOOL WINAPI termctrl(DWORD type) { termreset(); return FALSE; }

// crash (access violation, division by zero...): restore, and the system goes on with its normal handling
static LONG WINAPI termcrash(EXCEPTION_POINTERS *e) { termreset(); return EXCEPTION_CONTINUE_SEARCH; }

// abort() does not go through the exception filter
static void termabrt(int sig) { termreset(); signal(sig,SIG_DFL); raise(sig); }

void terminit(void)
{
winok[0]=GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE),&winmode[0])!=0;
winok[1]=GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE),&winmode[1])!=0;
wincp[0]=GetConsoleCP();
wincp[1]=GetConsoleOutputCP();
wincps=(wincp[0]!=0 && wincp[1]!=0);
if (!winok[0] && !winok[1] && !wincps) return;			// no console to protect
atexit(termatexit);
SetConsoleCtrlHandler(termctrl,TRUE);
SetUnhandledExceptionFilter(termcrash);
signal(SIGABRT,termabrt);
}

#endif

////////////////////////////////////////////////////////////////////////////
int main(int argc, char* argv[])
{
terminit();

char *filename;
if (argc>1) 
	filename=argv[1]; 
else 
	filename=(char*)"main.r3";
if (!r3compile(filename)) return -1;

#ifdef DEBUG
//dumpdicc();
//dumpcode();
#endif

runr3(boot);
return 0;
}
