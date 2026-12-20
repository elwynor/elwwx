###############################################################################
#####                 This makefile generates ELWWX.DLL                #####
###############################################################################
!include $(WGDEV)\src\gcrules.mak

     PARSEOPTS = $(PARSEOPTS) -I. -DIS30
!if $(OS) == WNT
     PARSEOPTS = $(PARSEOPTS) -DIPSWITCH
!endif

DEFILE =

VIRDIR = .\GCVIRDAT

VIRFILES = \
     GCVIRDAT\elwwxcf.vir

!if $(OS) == WNT
DLLLIB = $(DLLLIB) wgserver.lib galgsbl.lib galtcpip.lib galdns.lib galhttp.lib
MATHDLL =
DEFILE = 
!endif

!if $(OS) == WG2
# the DNS and HTTP import libraries are made from the .DEF files in WGDEV\LIB
.path.def = $(TEMPDIR);$(WGLIBDIR);$(WGDEV)\LIB
DLLLIB = $(DLLLIB) wgserver.lib galgsbl.lib galdns.lib galhttp.lib $(BORLAND)\lib\cl.lib $(BORLAND)\lib\mathh.lib ${DOSEXT}\bc4\lib\phapi.lib
MATHDLL = $(DOSEXT)\bc4\lib\fpdmy
DEFILE = $(WGLIBDIR)\mathdef.def
!endif

!if $(OS) == WNT
OBJFILES = \
     ${TEMPDIR}\cJSON.obj \
     ${TEMPDIR}\elwwx.obj 
!endif

!if $(OS) == WG2
OBJFILES = \
     ${TEMPDIR}\cJSON.obj \
     ${TEMPDIR}\elwwx.obj 
!endif

start:              \
     $(GCBUILD)     \
     elwwx.dll

elwwx.dll:         \
     elwwx.h       \
     $(OBJFILES)    \
     $(DLLLIB)      \
     $(DEFILE)      \
     $(VIRFILES)
     $(LINK) $(LIBCMD) @&&|
$(PRODLL) ${MATHDLL} $(OBJFILES)
$(RUNDIR)\$&
$(RUNDIR)\$&
$(DLLLIB) $(LINKDLL)
$(DEFILE)
|
