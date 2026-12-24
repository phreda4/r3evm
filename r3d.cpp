////////////////////////////////////////////////////////////
// r3 concatenative programing language - Pablo Hugo Reda
//
// Compiler to dword-code and virtual machine for r3 lang,
//  with cell size of 64 bits,
//

#define INLINEOFF

//#define OPTOFF
//#define DEBUG

//#define RPI   // Tested on a Raspberry PI 4

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>

#if defined(__linux__) || defined(__APPLE__) || defined(__HAIKU__)

#include <dlfcn.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <stdint.h>
#include <signal.h>
#include <fcntl.h>
#include <setjmp.h>
#include <sys/stat.h>

typedef int64_t __int64;
typedef int32_t __int32;
typedef int16_t __int16;
typedef uint64_t __uint64;
typedef uint32_t __uint32;
typedef uint16_t __uint16;

int hm1,hm2,hm3,hm4,hm5;

void *iniMshare(const char *fn, int size, int *h) {
*h = shm_open(fn, O_CREAT | O_RDWR, 0666);
if (*h == -1) { return MAP_FAILED;  }
if (ftruncate(*h, size) == -1) { close(*h);return MAP_FAILED;  }
void *res = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, *h, 0);
if (res == MAP_FAILED) { close(*h);  }
return res;
}

void endMshare(void *mm, int size, int *h) {
if (mm != MAP_FAILED) munmap(mm, size);
if (*h != -1) close(*h);
}

#else	// ------------------------------- WINDOWS
#include <windows.h>
#include <direct.h>

typedef unsigned __int64 __uint64;
typedef unsigned __int32 __uint32;
typedef unsigned __int16 __uint16;

HANDLE hm1,hm2,hm3,hm4,hm5;

void *iniMshare(const char *fn,int size,HANDLE *h) {
*h=OpenFileMappingA(FILE_MAP_ALL_ACCESS,NULL,fn);
if (*h==0) { *h=CreateFileMappingA(INVALID_HANDLE_VALUE,NULL,PAGE_READWRITE,0,size,fn); }
return MapViewOfFile(*h,FILE_MAP_ALL_ACCESS,0,0,size);
}

void endMshare(void *mm,int size,HANDLE *h) {
UnmapViewOfFile(mm);
CloseHandle(*h);
}

#endif
// ------------------------------- OS

//////////// shred mem

// names of the shared objects. With a session token (argv[2], given by the debugger) the names
// are unique per session, so an old or orphan r3d can not share them with a new one.
//  0 debug  1 bp  2 data  3 code  4 hist
static const char *shmsess=NULL;
static char shmbuf[5][64];
static const char *shmn(int i)
{
static const char *b[5]={"debug","bp","data","code","hist"};
if (shmsess) snprintf(shmbuf[i],64,"/%s.%s.mem",b[i],shmsess);
else snprintf(shmbuf[i],64,"/%s.mem",b[i]);
return shmbuf[i];
}

#ifdef _WIN32
static int shmbad(void *p) { return p==NULL; }
static void shmclean(void) { }			// named mappings die with the last handle
#else
static int shmbad(void *p) { return p==MAP_FAILED; }
// the objects of a previous run (any state, any size) are removed: every run starts from zero
static void shmclean(void) { for (int i=0;i<5;i++) shm_unlink(shmn(i)); }
#endif

//--- this memory is shared for debugging
//--- this memory is shared for debugging
// 4kb
typedef struct {
	__int64 vmstate; // msg
	__int64 vminfo; // msg
    __int64 ip;
    __int64 TOS;
    __int64 *NOS;
    __int64 *RTOS;
    __int64 REGA;
    __int64 REGB;
    __int64 datastack[252];
    __int64 retstack[252];
} VirtualMachine;

//--- this memory is shared for debugging
//--- this memory is shared for debugging

VirtualMachine *vm;

#define vmstate (vm->vmstate)
#define vminfo (vm->vminfo)
#define ip (vm->ip)
#define TOS (vm->TOS)
#define NOS (vm->NOS)
#define RTOS (vm->RTOS)
#define REGA (vm->REGA)
#define REGB (vm->REGB)
#define datastack (vm->datastack)
#define retstack (vm->retstack)

//////////// shred mem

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
Include includes[128];
int cntstacki;
int stacki[128];

//---- local dicctionary
struct Indice {	char *nombre;int mem;short info;short inc; };

int cntdicc,includenow;
int dicclocal;
Indice dicc[8192];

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

// http://www.devmaster.net/articles/fixed-point-optimizations/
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
printf("\n");
}

void dumpcode()
{
printf("code\n");
printf("boot:%x\n",boot);
for(int i=1;i<memc;i++) {
	printf("%x:%x:",i,memcode[i]);
	printcode(memcode[i]);
	if ((memcode[i]&0xff)>=AFECH) printf("***\n");
	}
printf("\n");
}

void dumpinc()
{
printf("includes\n");
for(int i=0;i<cntincludes;i++) {
	printf("%d. ",i);
	printword(includes[i].nombre);
	printf("\n");
	}
for(int i=0;i<cntstacki;i++) {
	printf("%d. %d\n",i,stacki[i]);
	}
}

void dumpdicc()
{
printf("diccionario\n");
for(int i=0;i<cntdicc;i++) {
	printf("%d. ",i);
	printword(dicc[i].nombre);
	printf("%x ",dicc[i].mem);
	printf("%x \n",dicc[i].info);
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
#ifndef OPTOFF
int k=nro&0xff;
if (k!=JMPR) {		// the offsets of a block are already calculated
	if (!fusedrop(memc-3) && k!=LIT && k!=ADR && k!=VAR) fusedrop(memc-2);
	}
#endif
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
dicc[cntdicc].inc=includenow;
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
dicc[cntdicc].inc=includenow;
cntdicc++;
if (*(str+1)<33) {
	ex=boot;boot=memc;
	if (ex!=-1) {
		dicc[cntdicc-1].info|=0x8;	// flag for call boot
		codetok((ex<<8)|CALL); } // call to prev boot code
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
int whi=false;
for (int i=from;i<to;i++) {
	int op=memcode[i]&0xff;
	if (op>=ZIF && op<=IFBT && (memcode[i]>>8)==0) { // patch while
		memcode[i]|=(memc-i)<<8;	// full dir
		whi=true;
	} else if (op>=IFL1 && op<=IFNAND1 && (memcode[i]&0xff00)==0) { // patch while
		memcode[i]|=((memc-i)<<8)&0xff00; // byte dir
		whi=true;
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

#ifndef OPTOFF // DISABLE
///////////////////////// OPTIMIZATION
// CONSTANT FOLDING
#ifndef INLINEOFF
if (n>=AND && n<=FP2F && (tokpre&0xff)==LIT) {
	if (constfold(n,tokpre,tokpre2)==1) return;
	}
#endif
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
#endif
///////////////////////// OPTIMIZATION

// ALWAYS VAR SYSCALL !!!
if (n>=SYSCALL0 && n<=SYSCALL10 && (tokpre&0xff)==VAR) {
	memcode[memc-1]=(tokpre^VAR)|n;
	return;
	} // show error if not??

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


#ifndef OPTOFF
#ifndef INLINEOFF
if ((dicc[n].info&6)==2) {
	//printword(dicc[n].nombre);printf(" INLINE %x (%x)\n",dicc[n].mem,dicc[n].info);
	compilainline(dicc[n].mem);return; } // INLINE, no ;;
#endif
#endif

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
while (*lc>31||*lc==9) {
	if (*lc==0x25) *le++=0x25;
	*le++=*lc++;
	};
*le=0;
*nextcr(name)=0;
FILE *errf = fopen("error.log", "w");
fprintf(errf,"FILE:%s LINE:%d CHAR:%ld\n\n",name,line,cerror-lca);
fprintf(errf,"%4d|%s\n     ",line,linee);
for(char *p=lca;p<cerror;p++) if (*p==9) fprintf(errf,"\t"); else fprintf(errf," ");
fprintf(errf,"^- %s\n",werror);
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
  if (r3tok5(str,"HAI|")) { // haiku specific
    return str+4;
  }
#elif defined(__linux__)
  if (r3tok5(str,"LIN|")) {	// linux specific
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
#elif defined(__ANDROID__)
  if (r3tok5(str,"AND|")) {	// android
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
	fprintf(errf,"FILE:%s\n\n%s not found\n",from,filename);
	fclose(errf);
	cerror=(char*)1;
	return 0;
	}
fseek(f,0,SEEK_END);len=ftell(f);fseek(f,0,SEEK_SET);
buff=(char*)malloc(len+1);
if (!buff) return 0;
if (fread(buff, 1, len, f) != (size_t)len) {}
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

char *sourcecode;

// Compile code in file
int r3compile(char *name)
{
fprintf(stderr,"\nr3debug - PHREDA\n");
fprintf(stderr,"compile:%s...",name);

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

cntdicc=0;
dicclocal=0;
boot=-1;
memc=1; // direccion 0 para null
memd=0;

memcode=(int*)iniMshare(shmn(3),sizeof(int)*memcsize,&hm4);
memdata=(char*)iniMshare(shmn(2),memdsize,&hm2);
if (shmbad(memcode)||shmbad(memdata)) { printf("shared memory failed\n");return 0; }

// tokenize includes
for (int i=0;i<cntstacki;i++) {
	includenow=i;
	if (!r3token(includes[stacki[i]].str)) {
		printerror(includes[stacki[i]].nombre,includes[stacki[i]].str);
		endMshare((void*)memdata,memdsize,&hm2);
		return 0;
		}
	dicclocal=cntdicc;
	}
// last tokenizer
includenow=cntstacki;
if (!r3token(sourcecode)) {
	printerror(name,sourcecode);
	endMshare((void*)memdata,memdsize,&hm2);
	return 0;
	}
return -1;
}

void freesrc(void){
freeinc();
free(sourcecode);
}

//----------------------
/*--------RUNER--------*/
//----------------------
/////////////////////////////////////////////////////////////

void memset32(__uint32 *dest,__uint32 val, __uint32 count)
{ while (count--) *dest++ = val; }

void memset64(__uint64 *dest,__uint64 val,__uint32 count)
{ while (count--) *dest++ = val; }


/////////////////////////////////////////////////////////////////////
// run code, from adress "boot"
void startr3(int boot) {
retstack[252-1]=0;
ip=boot;
TOS=0;
NOS=&datastack[0];
RTOS=&retstack[252 - 1];
REGA=0;REGB=0;
}

#pragma GCC diagnostic ignored "-Wregister"

void stepr3() {
register __int64 op=memcode[ip++];
switch(op&0xff){
	case FIN:ip=*RTOS;RTOS++;return; 								// ;
	case LIT:NOS++;*NOS=TOS;TOS=op>>8;return;				// LIT1
	case ADR:NOS++;*NOS=TOS;TOS=(__int64)&memdata[op>>8];return;// LIT adr
	case CALL:RTOS--;*RTOS=ip;ip=(unsigned int)op>>8;return;	// CALL
	case VAR:NOS++;*NOS=TOS;TOS=*(__int64*)&memdata[op>>8];return;// VAR
	case EX:RTOS--;*RTOS=ip;ip=TOS;TOS=*NOS;NOS--;return;	//EX
	case ZIF:if (TOS!=0) {ip+=(op>>8);}; return;//ZIF
	case UIF:if (TOS==0) {ip+=(op>>8);}; return;//UIF
	case PIF:if (TOS<0) {ip+=(op>>8);}; return;//PIF
	case NIF:if (TOS>=0) {ip+=(op>>8);}; return;//NIF
	case IFL:if (TOS<=*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;return;//IFL
	case IFG:if (TOS>=*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;return;//IFG
	case IFE:if (TOS!=*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;return;//IFN
	case IFGE:if (TOS>*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;return;//IFGE
	case IFLE:if (TOS<*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;return;//IFLE
	case IFNE:if (TOS==*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;return;//IFNO
	case IFAND:if (!(TOS&*NOS)) {ip+=(op>>8);} TOS=*NOS;NOS--;return;//IFNA
	case IFNAND:if (TOS&*NOS) {ip+=(op>>8);} TOS=*NOS;NOS--;return;//IFAN
	case IFBT:if ((__uint64)(*(NOS-1)-*NOS)>(__uint64)(TOS-(*NOS))){ip+=(op>>8);} TOS=*(NOS-1);NOS-=2;return;
	case DUP:NOS++;*NOS=TOS;return;			//DUP
	case DROP:TOS=*NOS;NOS--;return;			//DROP
	case OVER:NOS++;*NOS=TOS;TOS=*(NOS-1);return;//OVER
	case PICK2:NOS++;*NOS=TOS;TOS=*(NOS-2);return;//PICK2
	case PICK3:NOS++;*NOS=TOS;TOS=*(NOS-3);return;//PICK3
	case PICK4:NOS++;*NOS=TOS;TOS=*(NOS-4);return;//PICK4
	case SWAP:op=*NOS;*NOS=TOS;TOS=op;return;	//SWAP
	case NIP:NOS--;return; 						//NIP
	case ROT:op=TOS;TOS=*(NOS-1);*(NOS-1)=*NOS;*NOS=op;return;//ROT
	case MROT:op=TOS;TOS=*(NOS);*NOS=*(NOS-1);*(NOS-1)=op;return;//-ROT
	case DUP2:op=*NOS;NOS++;*NOS=TOS;NOS++;*NOS=op;return;//DUP2
	case DROP2:NOS--;TOS=*NOS;NOS--;return;			//DROP2
	case DROP3:NOS-=2;TOS=*NOS;NOS--;return;			//DROP3
	case DROP4:NOS-=3;TOS=*NOS;NOS--;return;			//DROP4
	case OVER2:NOS++;*NOS=TOS;TOS=*(NOS-3);
		NOS++;*NOS=TOS;TOS=*(NOS-3);return;//OVER2
	case SWAP2:op=*NOS;*NOS=*(NOS-2);*(NOS-2)=op;
		op=TOS;TOS=*(NOS-1);*(NOS-1)=op;return;//SWAP2
	case TOR:RTOS--;*RTOS=TOS;TOS=*NOS;NOS--;return;//>r
	case RFROM:NOS++;*NOS=TOS;TOS=*RTOS;RTOS++;return;//r>
	case ERRE:NOS++;*NOS=TOS;TOS=*RTOS;return;		//r@
	case AND:TOS&=*NOS;NOS--;return;				//AND
	case OR:TOS|=*NOS;NOS--;return;				//OR
	case XOR:TOS^=*NOS;NOS--;return;				//XOR
	case NAND:TOS=(~TOS)&(*NOS);NOS--;return;	//NAND
	case ADD:TOS=*NOS+TOS;NOS--;return;			//SUMA
	case SUB:TOS=*NOS-TOS;NOS--;return;			//RESTA
	case MUL:TOS=*NOS*TOS;NOS--;return;			//MUL
	case DIV:TOS=(*NOS/TOS);NOS--;return;		//DIV
	case SHL:TOS=*NOS<<TOS;NOS--;return;			//SAl
	case SHR:TOS=*NOS>>TOS;NOS--;return;			//SAR
	case SHR0:TOS=((__uint64)*NOS)>>TOS;NOS--;return;//SHR
	case MOD:TOS=*NOS%TOS;NOS--;return;				//MOD
	case DIVMOD:op=*NOS;*NOS=op/TOS;TOS=op%TOS;return;//DIVMOD
	case MULDIV:TOS=((__int128)(*(NOS-1))*(*NOS)/TOS);NOS-=2;return;	//MULDIV
	case MULSHR:TOS=(__int64)(((__int128)(*(NOS-1))*(*NOS))>>TOS);NOS-=2;return;//MULSHR
	case CDIVSH:TOS=(__int64)(((__int128)(*(NOS-1))<<TOS)/(*NOS));NOS-=2;return;//CDIVSH
	case NOT:TOS=~TOS;return;						//NOT
	case NEG:TOS=-TOS;return;				//NEG
	case ABS:if(TOS<0)TOS=-TOS;return;		//ABS
	case CSQRT:TOS=isqrt(TOS);return;		//CSQRT
	case CLZ:TOS=iclz(TOS);return;			//CLZ
	case CTZ:TOS=ictz(TOS);return;
	case MIN:if(*NOS<TOS)TOS=*NOS;NOS--;return;
	case MAX:if(*NOS>TOS)TOS=*NOS;NOS--;return;
	case I2FP:TOS=tofloat(TOS,150);return;
	case F2FP:TOS=tofloat(TOS,134);return;
	case FP2I:TOS=fromfloat(TOS,0);return;
	case FP2F:TOS=fromfloat(TOS,16);return;
	case FECH:TOS=*(__int64*)TOS;return;	//@
	case CFECH:TOS=*(char*)TOS;return;	//C@
	case WFECH:TOS=*(__int16*)TOS;return;//W@
	case DFECH:TOS=*(__int32*)TOS;return;//D@
	case FECHPLUS:NOS++;*NOS=TOS+8;TOS=*(__int64*)TOS;return;//@+
	case CFECHPLUS:NOS++;*NOS=TOS+1;TOS=*(char*)TOS;return;// C@+
	case WFECHPLUS:NOS++;*NOS=TOS+2;TOS=*(__int16*)TOS;return;//W@+
	case DFECHPLUS:NOS++;*NOS=TOS+4;TOS=*(__int32*)TOS;return;//D@+
	case STOR:*(__int64*)TOS=(__int64)*NOS;NOS--;TOS=*NOS;NOS--;return;// !
	case CSTOR:*(char*)TOS=(char)*NOS;NOS--;TOS=*NOS;NOS--;return;//C!
	case WSTOR:*(__int16*)TOS=*NOS;NOS--;TOS=*NOS;NOS--;return;//W!
	case DSTOR:*(__int32*)TOS=*NOS;NOS--;TOS=*NOS;NOS--;return;//D!
	case STOREPLUS:*(__int64*)TOS=*NOS;NOS--;TOS+=8;return;// !+
	case CSTOREPLUS:*(char*)TOS=*NOS;NOS--;TOS++;return;//C!+
	case WSTOREPLUS:*(__int16*)TOS=*NOS;NOS--;TOS+=2;return;//W!+
	case DSTOREPLUS:*(__int32*)TOS=*NOS;NOS--;TOS+=4;return;//D!+
	case INCSTOR:*(__int64*)TOS+=*NOS;NOS--;TOS=*NOS;NOS--;return;//+!
	case CINCSTOR:*(char*)TOS+=*NOS;NOS--;TOS=*NOS;NOS--;return;//C+!
	case WINCSTOR:*(__int16*)TOS+=*NOS;NOS--;TOS=*NOS;NOS--;return;//W+!
	case DINCSTOR:*(__int32*)TOS+=*NOS;NOS--;TOS=*NOS;NOS--;return;//D+!

	case TOA:REGA=TOS;TOS=*NOS;NOS--;return; //>A
	case ATO:NOS++;*NOS=TOS;TOS=REGA;return; //A>
	case AA:REGA+=TOS;TOS=*NOS;NOS--;return;//A+

	case AF:NOS++;*NOS=TOS;TOS=*(__int64*)REGA;return;//A@
	case AS:*(__int64*)REGA=TOS;TOS=*NOS;NOS--;return;//A!
	case AFA:NOS++;*NOS=TOS;TOS=*(__int64*)REGA;REGA+=8;return;//A@+
	case ASA:*(__int64*)REGA=TOS;TOS=*NOS;NOS--;REGA+=8;return;//A!+
	case CAF:NOS++;*NOS=TOS;TOS=*(char*)REGA;return;//cA@
	case CAS:*(char*)REGA=TOS;TOS=*NOS;NOS--;return;//cA!
	case CAFA:NOS++;*NOS=TOS;TOS=*(char*)REGA;REGA++;return;//cA@+
	case CASA:*(char*)REGA=TOS;TOS=*NOS;NOS--;REGA++;return;//cA!+
	case DAF:NOS++;*NOS=TOS;TOS=*(__int32*)REGA;return;//dA@
	case DAS:*(__int32*)REGA=TOS;TOS=*NOS;NOS--;return;//dA!
	case DAFA:NOS++;*NOS=TOS;TOS=*(__int32*)REGA;REGA+=4;return;//dA@+
	case DASA:*(__int32*)REGA=TOS;TOS=*NOS;NOS--;REGA+=4;return;//dA!+

	case TOB:REGB=TOS;TOS=*NOS;NOS--;return; //>B
	case BTO:NOS++;*NOS=TOS;TOS=REGB;return; //B>
	case BA:REGB+=TOS;TOS=*NOS;NOS--;return;//B+

	case BF:NOS++;*NOS=TOS;TOS=*(__int64*)REGB;return;//B@
	case BS:*(__int64*)REGB=TOS;TOS=*NOS;NOS--;return;//B!
	case BFA:NOS++;*NOS=TOS;TOS=*(__int64*)REGB;REGB+=8;return;//B@+
	case BSA:*(__int64*)REGB=TOS;TOS=*NOS;NOS--;REGB+=8;return;//B!+

	case CBF:NOS++;*NOS=TOS;TOS=*(char*)REGB;return;//cB@
	case CBS:*(char*)REGB=TOS;TOS=*NOS;NOS--;return;//cB!
	case CBFA:NOS++;*NOS=TOS;TOS=*(char*)REGB;REGB++;return;//cB@+
	case CBSA:*(char*)REGB=TOS;TOS=*NOS;NOS--;REGB++;return;//cB!+

	case DBF:NOS++;*NOS=TOS;TOS=*(__int32*)REGB;return;//dB@
	case DBS:*(__int32*)REGB=TOS;TOS=*NOS;NOS--;return;//dB!
	case DBFA:NOS++;*NOS=TOS;TOS=*(__int32*)REGB;REGB+=4;return;//dB@+
	case DBSA:*(__int32*)REGB=TOS;TOS=*NOS;NOS--;REGB+=4;return;//dB!+

	case SAVEAB:RTOS--;*RTOS=REGA;RTOS--;*RTOS=REGB;return;// ab[
	case LOADBA:REGB=*RTOS;RTOS++;REGA=*RTOS;RTOS++;return;// ]ba

	case MOVED://QMOVE
//		W=(unsigned __int64)*(NOS-1);op=(unsigned __int64)*NOS;
//		while (TOS--) { *(unsigned __int64*)W=*(unsigned __int64*)op;W+=8;op+=8; }
		memcpy((void*)*(NOS-1),(void*)*NOS,TOS<<3);
		NOS-=2;TOS=*NOS;NOS--;return;
	case MOVEA://MOVE>
//		W=(unsigned __int64)*(NOS-1)+(TOS<<3);op=(unsigned __int64)*NOS+(TOS<<3);
//		while (TOS--) { W-=8;op-=8;*(unsigned __int64*)W=*(unsigned __int64*)op; }
		memmove((void*)*(NOS-1),(void*)*NOS,TOS<<3);
		NOS-=2;TOS=*NOS;NOS--;return;
	case FILL://QFILL
//		W=(unsigned __int64)*(NOS-1);op=*NOS;while (TOS--) { *(unsigned __int64*)W=op;W+=8; }
		memset64((__uint64*)*(NOS-1),*NOS,TOS);
		NOS-=2;TOS=*NOS;NOS--;return;

	case CMOVED://CMOVE
//		W=(__int64)*(NOS-1);op=(__int64)*NOS;
//		while (TOS--) { *(char*)W=*(char*)op;W++;op++; }
		memcpy((void*)*(NOS-1),(void*)*NOS,TOS);
		NOS-=2;TOS=*NOS;NOS--;return;
	case CMOVEA://CMOVE>
//		W=(__int64)*(NOS-1)+TOS;op=(__int64)*NOS+TOS;
//		while (TOS--) { W--;op--;*(char*)W=*(char*)op; }
		memmove((void*)*(NOS-1),(void*)*NOS,TOS);
		NOS-=2;TOS=*NOS;NOS--;return;
	case CFILL://CFILL
//		W=(__int64)*(NOS-1);op=*NOS;while (TOS--) { *(char*)W=op;W++; }
		memset((void*)*(NOS-1),*NOS,TOS);
		NOS-=2;TOS=*NOS;NOS--;return;


	case DMOVED://MOVE
//		W=(__int64)*(NOS-1);op=(__int64)*NOS;
//		while (TOS--) { *(int*)W=*(int*)op;W+=4;op+=4; }
		memcpy((void*)*(NOS-1),(void*)*NOS,TOS<<2);
		NOS-=2;TOS=*NOS;NOS--;return;
	case DMOVEA://MOVE>
//		W=(__int64)*(NOS-1)+(TOS<<2);op=(__int64)(*NOS)+(TOS<<2);
//		while (TOS--) { W-=4;op-=4;*(int*)W=*(int*)op; }
		memmove((void*)*(NOS-1),(void*)*NOS,TOS<<2);
		NOS-=2;TOS=*NOS;NOS--;return;
	case DFILL://FILL
//		W=*(NOS-1);op=*NOS;while (TOS--) { *(int*)W=op;W+=4; }
		memset32((__uint32*)*(NOS-1),*NOS,TOS);
		NOS-=2;TOS=*NOS;NOS--;return;
	case MEM://"MEM"
		NOS++;*NOS=TOS;TOS=(__int64)&memdata[memd];return;

#if defined(__linux__) || defined(__APPLE__) || defined(__HAIKU__)
	case LOADLIB: // "" -- hmo
		TOS=(__int64)dlopen((char*)TOS,RTLD_NOW);return; //RTLD_LAZY 1 RTLD_NOW 2
	case GETPROCA: // hmo "" -- ad
		TOS=(__int64)dlsym((void*)*NOS,(char*)TOS);NOS--;return;
#else	// WINDOWS
	case LOADLIB: // "" -- hmo
		TOS=(__int64)LoadLibraryA((char*)TOS);return;
	case GETPROCA: // hmo "" -- ad
		TOS=(__int64)GetProcAddress((HMODULE)*NOS,(char*)TOS);NOS--;return;
#endif

	case SYSCALL0: // adr -- rs
		op=*(__int64*)&memdata[op>>8];
		NOS++;*NOS=TOS;TOS=(__int64)(* (__int64(*)())op)();return;
	case SYSCALL1: // a0 adr -- rs
		op=*(__int64*)&memdata[op>>8];
		TOS=(__int64)(* (__int64(*)(__int64))op)(TOS);return;
	case SYSCALL2: // a0 adr -- rs
		op=*(__int64*)&memdata[op>>8];
		TOS=(__int64)(* (__int64(*)(__int64,__int64))op)(*NOS,TOS);NOS--;return;
	case SYSCALL3: // a1 a0 adr -- rs
		op=*(__int64*)&memdata[op>>8];
		TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64))op)(*(NOS-1),*NOS,TOS);NOS-=2;return;
	case SYSCALL4: // a1 a0 adr -- rs
		op=*(__int64*)&memdata[op>>8];
		TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64))op)(*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=3;return;
	case SYSCALL5: // a1 a0 adr -- rs
		op=*(__int64*)&memdata[op>>8];
		TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64))op)(*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=4;return;
	case SYSCALL6: // a1 a0 adr -- rs
		op=*(__int64*)&memdata[op>>8];
		TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64,__int64))op)(*(NOS-4),*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=5;return;
	case SYSCALL7: // a1 a0 adr -- rs
		op=*(__int64*)&memdata[op>>8];
		TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64,__int64,__int64))op)(*(NOS-5),*(NOS-4),*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=6;return;
	case SYSCALL8: // a1 a0 adr -- rs
		op=*(__int64*)&memdata[op>>8];
		TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64))op)(*(NOS-6),*(NOS-5),*(NOS-4),*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=7;return;
	case SYSCALL9: // a1 a0 adr -- rs
		op=*(__int64*)&memdata[op>>8];
		TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64))op)(*(NOS-7),*(NOS-6),*(NOS-5),*(NOS-4),*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=8;return;
	case SYSCALL10: // a1 a0 adr -- rs
		op=*(__int64*)&memdata[op>>8];
		TOS=(__int64)(* (__int64(*)(__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64,__int64))op)(*(NOS-8),*(NOS-7),*(NOS-6),*(NOS-5),*(NOS-4),*(NOS-3),*(NOS-2),*(NOS-1),*NOS,TOS);NOS-=9;return;
/* -- DEBUG
	case DOT:printf("%llx ",TOS);TOS=*NOS;NOS--;return;
	case DOTS:printf((char*)TOS);TOS=*NOS;NOS--;return;
*/
//	case ENDWORD: return;
//----------------- ONLY INTERNAL
	case JMP:ip=(op>>8);return;//JMP							// JMP
	case JMPR:ip+=(op>>8);return;//JMP						// JMPR
	case LIT2:TOS=(TOS&0xffffff)|((op>>8)<<24);return;	// LIT ....xxxxxxaaaaaa
	case LIT3:TOS=(TOS&0xffffffffffff)|((op>>8)<<48);return;// LIT xxxx......aaaaaa
	case LITF:NOS++;*NOS=TOS;TOS=*(__int64*)(&memcode[ip]);ip+=2;return; // insegure for optimization
//----------------- OPTIMIZED WORD
#ifndef OPTOFF // DISABLE
	case AND1:TOS&=op>>8;return;
	case OR1:TOS|=op>>8;return;
	case XOR1:TOS^=op>>8;return;
	case NAND1:TOS&=~(op>>8);return;
	case ADD1:TOS+=op>>8;return;
	case SUB1:TOS-=op>>8;return;
	case MUL1:TOS*=op>>8;return;
	case DIV1:TOS/=op>>8;return;
	case SHL1:TOS<<=op>>8;return;
	case SHR1:TOS>>=op>>8;return;
	case SHR01:TOS=(__uint64)TOS>>(op>>8);return;
	case MOD1:TOS=TOS%(op>>8);return;
	case DIVMOD1:op>>=8;NOS++;*NOS=TOS/op;TOS=TOS%op;return;//DIVMOD
	case MULDIV1:op>>=8;TOS=(__int128)(*NOS)*TOS/op;NOS--;return;//MULDIV
	case MULSHR1:op>>=8;TOS=((__int128)(*NOS)*TOS)>>op;NOS--;return;//MULSHR
	case CDIVSH1:op>>=8;TOS=((__int128)(*NOS)<<op)/TOS;NOS--;return;//CDIVSH

	case MULSHR2:op>>=8;TOS=((__int128)TOS*op)>>16;return;//MULSHR .. 234 16 *>>
	case CDIVSH2:op>>=8;TOS=(__int128)(TOS<<16)/op;return;//CDIVSH ... 23 16 <</

	case MULSHR3:TOS=((__int128)(*NOS)*TOS)>>16;NOS--;return;//MULSHR .. XX 16 *>>
	case CDIVSH3:TOS=(__int128)((*NOS)<<16)/TOS;NOS--;return;//CDIVSH .. XX 16 <</

	case IFL1:if ((op>>16)<=TOS) ip+=(op<<48>>56);return;//IFL <<32>>49
	case IFG1:if ((op>>16)>=TOS) ip+=(op<<48>>56);return;//IFG
	case IFE1:if ((op>>16)!=TOS) ip+=(op<<48>>56);return;//IFN
	case IFGE1:if ((op>>16)>TOS) ip+=(op<<48>>56);return;//IFGE
	case IFLE1:if ((op>>16)<TOS) ip+=(op<<48>>56);return;//IFLE
	case IFNE1:if ((op>>16)==TOS) ip+=(op<<48>>56);return;//IFNO
	case IFAND1:if (!((op>>16)&TOS)) ip+=(op<<48>>56);return;//IFNA
	case IFNAND1:if ((op>>16)&TOS) ip+=(op<<48>>56);return;//IFAN
	// signed and unsigned transformation
	case SHLR:TOS=(TOS<<((op>>8)&0xff))>>(op>>16);return; // SHLR  ( << >>) extend sign
	case SHLAR:TOS=(TOS>>((op>>8)&0x3f))&((unsigned)op>>14);return; // SHRAND  (>> and) unsigned
	// cte + @ c@ w@ d@
	case FECHa:TOS=*(__int64*)(TOS+(op>>8));return;//+ @
	case CFECHa:TOS=*(char*)(TOS+(op>>8));return;//+C@
	case WFECHa:TOS=*(__int16*)(TOS+(op>>8));return;//+W@
	case DFECHa:TOS=*(__int32*)(TOS+(op>>8));return;//+D@
	// cte + ! c! w! d!
	case STORa:*(__int64*)(TOS+(op>>8))=*NOS;TOS=*(NOS-1);NOS-=2;return;// + !
	case CSTORa:*(char*)(TOS+(op>>8))=*NOS;TOS=*(NOS-1);NOS-=2;return;//+ C!
	case WSTORa:*(__int16*)(TOS+(op>>8))=*NOS;TOS=*(NOS-1);NOS-=2;return;//+ W!
	case DSTORa:*(__int32*)(TOS+(op>>8))=*NOS;TOS=*(NOS-1);NOS-=2;return;//+ D!
	// 1|2|3 << + @ c@ w@ d@
	case FECH1:TOS=*(__int64*)((TOS<<1)+(*NOS));NOS--;return;//1<<+@
	case FECH2:TOS=*(__int64*)((TOS<<2)+(*NOS));NOS--;return;//2<<+@
	case FECH3:TOS=*(__int64*)((TOS<<3)+(*NOS));NOS--;return;//3<<+@
	case CFECH1:TOS=*(char*)((TOS<<1)+(*NOS));NOS--;return;//1<<+C@
	case CFECH2:TOS=*(char*)((TOS<<2)+(*NOS));NOS--;return;//2<<+C@
	case CFECH3:TOS=*(char*)((TOS<<3)+(*NOS));NOS--;return;//3<<+C@
	case WFECH1:TOS=*(__int16*)((TOS<<1)+(*NOS));NOS--;return;//1<<+W@
	case WFECH2:TOS=*(__int16*)((TOS<<2)+(*NOS));NOS--;return;//2<<+W@
	case WFECH3:TOS=*(__int16*)((TOS<<3)+(*NOS));NOS--;return;//3<<+W@
	case DFECH1:TOS=*(__int32*)((TOS<<1)+(*NOS));NOS--;return;//1<<+D@
	case DFECH2:TOS=*(__int32*)((TOS<<2)+(*NOS));NOS--;return;//2<<+D@
	case DFECH3:TOS=*(__int32*)((TOS<<3)+(*NOS));NOS--;return;//3<<+D@
	// 1|2|3 << + ! c! w! d!
	case STOR1:*(__int64*)((TOS<<1)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;// 1<<+!
	case STOR2:*(__int64*)((TOS<<2)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;// 2<<+!
	case STOR3:*(__int64*)((TOS<<3)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;// 3<<+!
	case CSTOR1:*(char*)((TOS<<1)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;//1<<+C!
	case CSTOR2:*(char*)((TOS<<2)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;//2<<+C!
	case CSTOR3:*(char*)((TOS<<3)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;//3<<+C!
	case WSTOR1:*(__int16*)((TOS<<1)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;//1<<+W!
	case WSTOR2:*(__int16*)((TOS<<2)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;//2<<+W!
	case WSTOR3:*(__int16*)((TOS<<3)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;//3<<+W!
	case DSTOR1:*(__int32*)((TOS<<1)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;//1<<+D!
	case DSTOR2:*(__int32*)((TOS<<2)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;//2<<+D!
	case DSTOR3:*(__int32*)((TOS<<3)+(*NOS))=*(NOS-1);TOS=*(NOS-2);NOS-=3;return;//3<<+D!
	case AA1:REGA+=(op>>8);return;//LIT A+
	case BA1:REGB+=(op>>8);return;//LIT B+
	case MIN1:{__int64 k=(int)op>>8;if(k<TOS)TOS=k;}return;
	case MAX1:{__int64 k=(int)op>>8;if(k>TOS)TOS=k;}return;

	//(__int64)&memdata[op>>8]
	// 'var MEM
	case AFECH: NOS++;*NOS=TOS;TOS=*(__int64*)&memdata[op>>8];return;//@
	case ACFECH:NOS++;*NOS=TOS;TOS=*(char*)&memdata[op>>8];return;	//C@
	case AWFECH:NOS++;*NOS=TOS;TOS=*(__int16*)&memdata[op>>8];return;//W@
	case ADFECH:NOS++;*NOS=TOS;TOS=*(__int32*)&memdata[op>>8];return;//D@

	case AFECHPLUS: op=(__int64)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+8;TOS=*(__int64*)op;return;//@+
	case ACFECHPLUS:op=(__int64)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+1;TOS=*(char*)op;return;// C@+
	case AWFECHPLUS:op=(__int64)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+2;TOS=*(__int16*)op;return;//W@+
	case ADFECHPLUS:op=(__int64)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+4;TOS=*(__int32*)op;return;//D@+

	case ASTOR: *(__int64*)&memdata[op>>8]=TOS;TOS=*NOS;NOS--;return;// !
	case ACSTOR:*(char*)&memdata[op>>8]=TOS;TOS=*NOS;NOS--;return;//C!
	case AWSTOR:*(__int16*)&memdata[op>>8]=TOS;TOS=*NOS;NOS--;return;//W!
	case ADSTOR:*(__int32*)&memdata[op>>8]=TOS;TOS=*NOS;NOS--;return;//D!

	case ASTOREPLUS: op=(__int64)&memdata[op>>8];*(__int64*)op=TOS;TOS=op+8;return;// !+
	case ACSTOREPLUS:op=(__int64)&memdata[op>>8];*(char*)op=TOS;TOS=op+1;return;//C!+
	case AWSTOREPLUS:op=(__int64)&memdata[op>>8];*(__int16*)op=TOS;TOS=op+2;return;//W!+
	case ADSTOREPLUS:op=(__int64)&memdata[op>>8];*(__int32*)op=TOS;TOS=op+4;return;//D!+

	case AINCSTOR: *(__int64*)&memdata[op>>8]+=TOS;TOS=*NOS;NOS--;return;//+!
	case ACINCSTOR:*(char*)&memdata[op>>8]+=TOS;TOS=*NOS;NOS--;return;//C+!
	case AWINCSTOR:*(__int16*)&memdata[op>>8]+=TOS;TOS=*NOS;NOS--;return;//W+!
	case ADINCSTOR:*(__int32*)&memdata[op>>8]+=TOS;TOS=*NOS;NOS--;return;//D+!
	// var MEM
	//*(__int64*)&memdata[op>>8]
	case VFECH: op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;TOS=*(__int64*)op;return;//@
	case VCFECH:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;TOS=*(char*)op;return;	//C@
	case VWFECH:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;TOS=*(__int16*)op;return;//W@
	case VDFECH:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;TOS=*(__int32*)op;return;//D@

	case VFECHPLUS: op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+8;TOS=*(__int64*)op;return;//@+
	case VCFECHPLUS:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+1;TOS=*(char*)op;return;// C@+
	case VWFECHPLUS:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+2;TOS=*(__int16*)op;return;//W@+
	case VDFECHPLUS:op=*(__int64*)&memdata[op>>8];NOS++;*NOS=TOS;NOS++;*NOS=op+4;TOS=*(__int32*)op;return;//D@+

	case VSTOR: op=*(__int64*)&memdata[op>>8];*(__int64*)op=TOS;TOS=*NOS;NOS--;return;// !
	case VCSTOR:op=*(__int64*)&memdata[op>>8];*(char*)op=TOS;TOS=*NOS;NOS--;return;//C!
	case VWSTOR:op=*(__int64*)&memdata[op>>8];*(__int16*)op=TOS;TOS=*NOS;NOS--;return;//W!
	case VDSTOR:op=*(__int64*)&memdata[op>>8];*(__int32*)op=TOS;TOS=*NOS;NOS--;return;//D!

	case VSTOREPLUS: op=*(__int64*)&memdata[op>>8];*(__int64*)op=TOS;TOS=op+8;return;// !+
	case VCSTOREPLUS:op=*(__int64*)&memdata[op>>8];*(char*)op=TOS;TOS=op+1;return;//C!+
	case VWSTOREPLUS:op=*(__int64*)&memdata[op>>8];*(__int16*)op=TOS;TOS=op+2;return;//W!+
	case VDSTOREPLUS:op=*(__int64*)&memdata[op>>8];*(__int32*)op=TOS;TOS=op+4;return;//D!+

	case VINCSTOR: op=*(__int64*)&memdata[op>>8];*(__int64*)op+=TOS;TOS=*NOS;NOS--;return;//+!
	case VCINCSTOR:op=*(__int64*)&memdata[op>>8];*(char*)op+=TOS;TOS=*NOS;NOS--;return;//C+!
	case VWINCSTOR:op=*(__int64*)&memdata[op>>8];*(__int16*)op+=TOS;TOS=*NOS;NOS--;return;//W+!
	case VDINCSTOR:op=*(__int64*)&memdata[op>>8];*(__int32*)op+=TOS;TOS=*NOS;NOS--;return;//D+!
	// superinstructions
	case DROPLIT:TOS=op>>8;return;
	case DROPVAR:TOS=*(__int64*)&memdata[op>>8];return;
	case ADDVAR:TOS+=*(__int64*)&memdata[op>>8];return;
	case STOR0:*(__int64*)&memdata[op>>8]=0;return;
#endif
	}
}
////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////
////////////////////////////////// DEBUG ///////////////////////////////////

void fword(FILE *f,char *s) {
while (*s>32) fputc(*s++,f);
}

// save info image
void saveimagen(const char *fn) {
__int64 value;
FILE *file=fopen(fn,"wb");if (file==NULL) return;
fwrite(&cntdicc,sizeof(short),1,file);
fwrite(&dicclocal,sizeof(short),1,file);
fwrite(&boot,sizeof(int),1,file);
fwrite(&memc,sizeof(int),1,file);
fwrite(&memd,sizeof(int),1,file);
fwrite(&memdsize,sizeof(int),1,file);
value=sizeof(int)*memcsize;
fwrite(&value,sizeof(int),1,file);
value=(__int64)memcode;
fwrite(&value,sizeof(__int64),1,file);
value=(__int64)memdata;
fwrite(&value,sizeof(__int64),1,file);
value=(__int64)&datastack[0]; // retstack=datastack+(252*8)
fwrite(&value,sizeof(__int64),1,file);
fwrite(&cntincludes,sizeof(short),1,file); // save in call order
value=0;
for(int i=0;i<cntincludes;i++) {
	fword(file,includes[stacki[i]].nombre);
	fwrite(&value,1,1,file);
	}
fclose(file);
}


void savedicc(const char *fn) {
FILE *file=fopen(fn,"wb");if (file==NULL) return;
__int64 v;
int pos=0;
char *p;
for (int i=0;i<cntdicc;i++) {
	v=((__int64)dicc[i].inc<<58)|((__int64)pos<<40)|(dicc[i].mem<<8)|dicc[i].info;
	fwrite((void*)&v,8,1,file);
	p=dicc[i].nombre;
	while (*p>32) {	p++;pos++;}
	pos++;
	}

for (int i=0;i<cntdicc;i++) {
	p=dicc[i].nombre;
	while (*p>32) fputc(*p++,file);
	fputc(0,file);
	}
fclose(file);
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

/////////////////////////////////////////////////////////////
//---- DEBUG PROTOCOL (the debugger side is r3/d4/infodebug.r3)
// Every word of the shared struct has ONE writer, so no update can be lost:
//  vminfo  (only the debugger writes) : cmd(8) | seq(16)<<8 | arg(24)<<24 | debugger beat(16)<<48
//          cmd: 0 stop, 1 play, 2 step, 3 step over, 5 step out, 6 restart, 7 run arg steps, 0xfe end. A new command = new cmd or seq.
//  vmstate (only the vm writes)       : mode(8) | error(24)<<8 | vm beat(16)<<32 | ack seq(16)<<48
//          mode: 0 stopped, 1 playing, 2/4 stepping, 0xfe ended (the vm stays: restart or end). The error stays until the next command.
// The vm leaves by itself if the debugger stops beating (30 s, or 120 s if it never did).
static volatile int vmmode=0;
static volatile int vmerr=0;
static volatile int vminstep=0;		// inside stepr3 (for the ip of an error)
static int vmack=0,vmbeat=0;
static int vmcount=0;		// steps left of a "run n steps" (0 = no limit)

// history of the last instructions: shared object "hist" = count (qword) + ring of HISTMAX ints (ip)
#define HISTMAX 256
#define HISTSIZE (8+HISTMAX*4)
static __int64 *histcnt=NULL;		// total of recorded steps (published with the state)
static int *histring=NULL;
static __int64 histn=0;

static void publish(void)
{
if (histcnt) *(volatile __int64*)histcnt=histn;
*(volatile __int64*)&vmstate=((__int64)(vmack&0xffff)<<48)|((__int64)(vmbeat&0xffff)<<32)
	|((__int64)(vmerr&0xffffff)<<8)|(__int64)(vmmode&0xff);
}

static __int64 nowms(void)
{
#ifdef _WIN32
return (__int64)GetTickCount64();
#else
struct timespec ts;
clock_gettime(CLOCK_MONOTONIC,&ts);
return (__int64)ts.tv_sec*1000+ts.tv_nsec/1000000;
#endif
}

#ifdef _WIN32

// no way back from here on windows: the error is published and it waits for the debugger to end it
LONG WINAPI error_filter(PEXCEPTION_POINTERS pExInfo) {
    DWORD code = pExInfo->ExceptionRecord->ExceptionCode;
	volatile __int64 *cw=(volatile __int64*)&vminfo;
	__int64 lastb=*cw>>48,tb=nowms();
	vmerr=(int)(code&0xffffff);vmmode=0;publish();
	for (;;) {
		__int64 c=*cw;
		if ((c&0xff)==0xfe) break;
		if ((c>>48)!=lastb) { lastb=c>>48;tb=nowms(); } else if (nowms()-tb>30000) break;
		vmbeat++;publish();
		Sleep(50);
		}
	termreset();	// terminal back to its state, after the debugger is done
    return EXCEPTION_EXECUTE_HANDLER;
}

void install_handler() { SetUnhandledExceptionFilter(error_filter); }
void uninstall_handler() { SetUnhandledExceptionFilter(termcrash); }

#else  // Linux/Unix

// A signal inside the vm does not end it: it is published as an error and the vm goes back to its loop
// (stopped), so the debugger can still look at it and step. sigsetjmp is in playr3.
static sigjmp_buf vmjmp;
static volatile int vmjmpok=0;

void error_handler(int sig) {
	if (vmjmpok) { vmerr=sig;siglongjmp(vmjmp,1); }
	termreset();  // not in the vm loop: restore the terminal and die with the same signal
	signal(sig, SIG_DFL);
	raise(sig);
}

static const int errsigs[]={SIGABRT,SIGBUS,SIGFPE,SIGILL,SIGSEGV,SIGPIPE};

void install_handler() {
    struct sigaction sa;
    memset(&sa,0,sizeof(sa));
    sa.sa_handler=error_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags=SA_ONSTACK;  // runs also if the stack of the vm is the problem
    for (unsigned i=0;i<sizeof(errsigs)/sizeof(errsigs[0]);i++) sigaction(errsigs[i],&sa,NULL);
}

void uninstall_handler() {
    vmjmpok=0;
    for (unsigned i=0;i<sizeof(errsigs)/sizeof(errsigs[0]);i++) signal(errsigs[i],SIG_DFL);
    termsignals();  // not SIG_DFL alone: the terminal stays protected until the end
}

#endif

int *breakpoint;

#define BPMAX 256			// ints in bp.mem (1024 bytes); the list ends with a 0
static void checkbreakpoint(void) {
int *bp=breakpoint;
for (int i=0;i<BPMAX && bp[i]!=0;i++) {
	if (ip==bp[i]) { vmmode=0; } //breakpoint
	}
}

// errors stop the vm and stay published until the next command; ip goes to the instruction that failed
static inline void checkr3(void){
// the arrays have 252 cells each: the check is at the end, not at the middle (it was 126)
if (NOS<(&datastack[0])) { vmerr=0x100;vmmode=0;ip--; }	// data underflow
else if (NOS>(&datastack[248])) { vmerr=0x200;vmmode=0;ip--; }	// data overflow
else if (RTOS<(&retstack[4])) { vmerr=0x300;vmmode=0;ip--; }	// return stack overflow
else if (RTOS>(&retstack[252])) { vmerr=0x400;vmmode=0;ip--; }	// return stack underflow
checkbreakpoint();
}

// state of playr3 is global: it must survive the siglongjmp
static __int64 *vmRS=NULL;
static char *initdata=NULL;		// copy of the data memory at the start: restart goes back to it
static __int64 vmlastcmd=0,vmlastb=0,vmtb=0;
static unsigned vmtick=0;

// the debugger beats in vminfo; no beat for 30 s (120 s if it never beat) = it is gone
static int vmgone=0;	// the debugger is gone: nobody else will remove the shared objects
static int vmorphan(__int64 c)
{
__int64 b=c>>48,now=nowms();
if (b!=vmlastb) { vmlastb=b;vmtb=now;return 0; }
if (now-vmtb>(vmlastb?30000:120000)) { vmgone=1;return 1; }
return 0;
}

void playr3(void) {
volatile __int64 *cw=(volatile __int64*)&vminfo;
vmmode=0;vmerr=0;vmack=0;publish();
vmtb=nowms();
#ifndef _WIN32
if (sigsetjmp(vmjmp,1)) {		// back from a signal inside the vm
	if (vminstep) { vminstep=0;ip--; }
	vmmode=0;publish();
	}
vmjmpok=1;
#endif
for (;;) {
	__int64 c=*cw;
	if (((c^vmlastcmd)&0xffffff)!=0) {		// new command
		vmlastcmd=c;
		vmack=(int)((c>>8)&0xffff);
		vmerr=0;vmcount=0;
		if (vmmode==0xfe && (c&0xff)!=6 && (c&0xff)!=0xfe) publish();	// ended: only restart or end
		else switch ((int)(c&0xff)) {
			case 1:vmmode=1;break;
			case 7:vmcount=(int)((c>>24)&0xffffff);vmmode=vmcount?1:0;break;	// run n steps
			case 2:vmmode=2;break;
			case 3:vmRS=RTOS;vmmode=4;break;		// over step
			case 5:vmRS=RTOS+1;vmmode=4;break;		// up step
			case 6:									// restart: data memory and vm as at the start
				if (initdata) memcpy(memdata,initdata,memdsize);
				startr3(boot);histn=0;vmmode=0;break;
			case 0xfe:vmmode=0xfe;publish();return;
			default:vmmode=0;break;				// 0 stop
			}
		publish();
		}
	switch (vmmode) {
	case 1: // play state
		if (ip==0) { vmmode=0xfe;publish();break; }	// ended, it waits for restart or end
		histring[histn&(HISTMAX-1)]=(int)ip;histn++;vminstep=1;stepr3();vminstep=0;checkr3();
		if (vmmode==1 && vmcount && --vmcount==0) vmmode=0;
		if (vmmode!=1) publish();
		else if ((++vmtick&0xffff)==0) {
			vmbeat++;publish();
			if (vmorphan(*cw)) { vmmode=0xfe;publish();return; }	// also while playing
			}
		break;
	case 2: //step
		if (ip==0) { vmmode=0xfe;publish();break; }	// ended, it waits for restart or end
		histring[histn&(HISTMAX-1)]=(int)ip;histn++;vminstep=1;stepr3();vminstep=0;checkr3();
		if (vmmode==2) vmmode=0;
		publish();
		break;
	case 4: // over/up step
		if (ip==0) { vmmode=0xfe;publish();break; }	// ended, it waits for restart or end
		histring[histn&(HISTMAX-1)]=(int)ip;histn++;vminstep=1;stepr3();vminstep=0;checkr3();
		if (vmmode==4 && vmRS<=RTOS) vmmode=0;
		if (vmmode!=4) publish();
		break;
	default: // stop state
#ifdef _WIN32
		Sleep(5);
#else
		usleep(5000);
#endif
		vmbeat++;publish();
		if (vmorphan(c)) { vmmode=0xfe;publish();return; }	// the debugger is gone
		break;
		}
	}
}

int main(int argc, char* argv[])
{
terminit();

char *filename;
if (argc>1)
	filename=argv[1];
else
	filename=(char*)"main.r3";

if (argc>2) {	// session token: letters and digits only (shared object names)
	static char sess[17];
	int n=0;
	for (char *t=argv[2];*t && n<16;t++)
		if ((*t>='0'&&*t<='9')||(*t>='a'&&*t<='z')||(*t>='A'&&*t<='Z')) sess[n++]=*t;
	sess[n]=0;
	if (n) shmsess=sess;
	}

#ifdef _WIN32
_mkdir("mem");
#else
mkdir("mem",0777);
#endif
shmclean();		// start from zero, with nothing of a previous run

if (!r3compile(filename)) return -1;

vm=(VirtualMachine*)iniMshare(shmn(0),4096,&hm1);
breakpoint=(int*)iniMshare(shmn(1),BPMAX*4,&hm3);
histcnt=(__int64*)iniMshare(shmn(4),HISTSIZE,&hm5);
if (shmbad(vm)||shmbad(breakpoint)||shmbad(histcnt)) { printf("shared memory failed\n");shmclean();return -1; }
memset((void*)vm,0,4096);
memset((void*)breakpoint,0,BPMAX*4);
memset((void*)histcnt,0,HISTSIZE);
histring=(int*)(histcnt+1);

// the vm is ready BEFORE the debugger can see the info files: it never reads an old state
startr3(boot);
vmmode=0;vmerr=0;vmack=0;vmbeat=0;publish();

saveimagen("mem/r3code.mem");
savedicc("mem/r3dicc.tmp");		// r3dicc.mem is the "ready" signal: it appears complete or not at all
remove("mem/r3dicc.mem");
rename("mem/r3dicc.tmp","mem/r3dicc.mem");

initdata=(char*)malloc(memdsize);
if (initdata) memcpy(initdata,memdata,memdsize);

freesrc();
install_handler();
////////// RUN /////////////
playr3();
uninstall_handler();
////////// RUN /////////////
vmmode=0xfe;publish();

endMshare((void*)breakpoint,BPMAX*4,&hm3);
endMshare((void*)histcnt,HISTSIZE,&hm5);
endMshare((void*)vm,4096,&hm1);
endMshare((void*)memcode,sizeof(int)*memcsize,&hm4);
endMshare((void*)memdata,memdsize,&hm2);
// no shm_unlink here: the debugger may still be connecting and has to see the end (it unlinks them),
// except when the debugger is gone
if (vmgone) shmclean();
return 0;
}
