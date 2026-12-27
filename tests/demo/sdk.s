# The functions of the console's SDK that demo.c calls: the engine answers them all (PPC_NATIVE), here they are only names.
.macro sdk names:vararg
.irp n, \names
.globl \n
.type \n,@function
\n:
    li 3, 0
    blr
.size \n, .-\n
.endr
.endm
.text
.globl __start
.type __start,@function
__start:
    lis 1, 0x8050
    li 0, -1
    stw 0, 0(1)
    stw 0, 4(1)
    stwu 1, -16(1)
    bl main
    b .
.size __start, .-__start
sdk OSInit, OSInitAlarm, OSReport, OSCreateThread, OSResumeThread, OSExitThread, OSGetCurrentThread, OSSleepThread, OSWakeupThread, OSYieldThread
sdk VIInit, VIConfigure, VISetNextFrameBuffer, VISetBlack, VIFlush, VIWaitForRetrace, VIGetRetraceCount
sdk PADInit, PADRead, AIInit, AIRegisterDMACallback, AIInitDMA, AIStartDMA, AISetDSPSampleRate, DCFlushRange, DVDInit
sdk GXInit, GXSetViewport, GXSetScissor, GXSetCopyClear, GXSetDispCopySrc, GXSetDispCopyDst, GXSetDispCopyYScale, GXCopyDisp, GXDrawDone, GXFlush
sdk GXClearVtxDesc, GXSetVtxDesc, GXSetVtxAttrFmt, GXSetNumChans, GXSetChanCtrl, GXSetNumTexGens, GXSetTexCoordGen2, GXSetNumTevStages
sdk GXSetTevOrder, GXSetTevOp, GXSetProjection, GXLoadPosMtxImm, GXSetCurrentMtx, GXSetZMode, GXSetBlendMode, GXSetColorUpdate, GXSetAlphaUpdate
sdk GXSetCullMode, GXInitTexObj, GXInitTexObjLOD, GXLoadTexObj, GXInvalidateTexAll, GXBegin, GXPosition3f32, GXColor4u8, GXTexCoord2f32, memcpy
