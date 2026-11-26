/* Hudson's msm sound library (Mario Party 4-7), silenced: every call succeeds and nothing plays.
   shortcut: temporary, so that the game can be brought up without sound. The real path is MusyX in
   native code (the snd* API msm is built on), which mixes in software where the console used its DSP. */
#include "../runtime.h"

PPC_NATIVE(msmSysInit) { c->r[3] = 0; }
PPC_NATIVE(msmSysCheckInit) { c->r[3] = 1; }
PPC_NATIVE(msmSysSetOutputMode) { c->r[3] = 1; }
PPC_NATIVE(msmSysGetOutputMode) { c->r[3] = 1; }
PPC_NATIVE(msmSysDelGroupAll) { c->r[3] = 0; }
PPC_NATIVE(msmSysGetSampSize) { c->r[3] = 32; }
PPC_NATIVE(msmSysDelGroupBase) { c->r[3] = 0; }
PPC_NATIVE(msmSysLoadGroupBase) { c->r[3] = 0; }
PPC_NATIVE(msmSysLoadGroupSet) { c->r[3] = 0; }
PPC_NATIVE(msmSysLoadGroup) { c->r[3] = 0; }
PPC_NATIVE(msmSysSetAux) { c->r[3] = 0; }
PPC_NATIVE(msmSysRegularProc) { (void)c; }
PPC_NATIVE(msmSeSetParam) { c->r[3] = 0; }
PPC_NATIVE(msmSePlay) { c->r[3] = 0; }
PPC_NATIVE(msmSeStop) { c->r[3] = 0; }
PPC_NATIVE(msmSePauseAll) { (void)c; }
PPC_NATIVE(msmSePause) { c->r[3] = 0; }
PPC_NATIVE(msmSeStopAll) { (void)c; }
PPC_NATIVE(msmSeSetListener) { c->r[3] = 0; }
PPC_NATIVE(msmSeUpdataListener) { c->r[3] = 0; }
PPC_NATIVE(msmSeDelListener) { (void)c; }
PPC_NATIVE(msmSeGetStatus) { c->r[3] = 0; }
PPC_NATIVE(msmSeGetNumPlay) { c->r[3] = 0; }
PPC_NATIVE(msmSeGetEntryID) { c->r[3] = 0; }
PPC_NATIVE(msmSeSetMasterVolume) { (void)c; }
PPC_NATIVE(msmMusPlay) { c->r[3] = 0; }
PPC_NATIVE(msmMusStop) { c->r[3] = 0; }
PPC_NATIVE(msmMusPauseAll) { (void)c; }
PPC_NATIVE(msmMusPause) { c->r[3] = 0; }
PPC_NATIVE(msmMusFdoutEnd) { (void)c; }
PPC_NATIVE(msmMusGetMidiCtrl) { c->r[3] = 0; }
PPC_NATIVE(msmMusStopAll) { (void)c; }
PPC_NATIVE(msmMusGetStatus) { c->r[3] = 0; }
PPC_NATIVE(msmMusGetNumPlay) { c->r[3] = 0; }
PPC_NATIVE(msmMusSetParam) { c->r[3] = 0; }
PPC_NATIVE(msmMusSetMasterVolume) { (void)c; }
PPC_NATIVE(msmStreamPlay) { c->r[3] = 0; }
PPC_NATIVE(msmStreamStop) { c->r[3] = 0; }
PPC_NATIVE(msmStreamPauseAll) { c->r[3] = 0; }
PPC_NATIVE(msmStreamPause) { c->r[3] = 0; }
PPC_NATIVE(msmStreamStopAll) { (void)c; }
PPC_NATIVE(msmStreamGetStatus) { c->r[3] = 0; }
PPC_NATIVE(msmStreamSetMasterVolume) { (void)c; }
PPC_NATIVE(msmStreamSetOutputMode) { (void)c; }
