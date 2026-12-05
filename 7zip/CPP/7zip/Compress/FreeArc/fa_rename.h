#define LzmaDec_DecodeReal_3 sdk25_LzmaDec_DecodeReal_3
// fa_rename.h - force-included into every vendored FreeArc translation unit.
//
// A few FreeArc helper functions use the same global names as 7-Zip's
// allocator (C/Alloc.c).  Since the FreeArc library is linked into the same
// binary as 7-Zip, its copies are renamed here so both implementations stay
// separate.

#ifndef ZIP7_FA_RENAME_H
#define ZIP7_FA_RENAME_H

#define MyAlloc   FA_MyAlloc
#define MyFree    FA_MyFree
#define MidAlloc  FA_MidAlloc
#define MidFree   FA_MidFree
#define BigAlloc  FA_BigAlloc
#define BigFree   FA_BigFree


/* Symbols of the FreeArc LZMA coder (2009 encoder, threading helpers) that
   would otherwise collide with 7-Zip's own C/LzmaEnc.c, C/LzFind.c and
   C/Threads.c when both are linked into one binary. */#define AutoResetEvent_Create fa09_AutoResetEvent_Create
#define AutoResetEvent_CreateNotSignaled fa09_AutoResetEvent_CreateNotSignaled
#define Bt3Zip_MatchFinder_GetMatches fa09_Bt3Zip_MatchFinder_GetMatches
#define Bt3Zip_MatchFinder_Skip fa09_Bt3Zip_MatchFinder_Skip
#define CriticalSection_Init fa09_CriticalSection_Init
#define Event_Reset fa09_Event_Reset
#define Event_Set fa09_Event_Set
#define GetMatchesSpec1 fa09_GetMatchesSpec1
#define Handle_WaitObject fa09_Handle_WaitObject
#define HandlePtr_Close fa09_HandlePtr_Close
#define Hc3Zip_MatchFinder_GetMatches fa09_Hc3Zip_MatchFinder_GetMatches
#define Hc3Zip_MatchFinder_Skip fa09_Hc3Zip_MatchFinder_Skip
#define lzma_compress fa09_lzma_compress
#define lzma_decompress fa09_lzma_decompress
#define LzmaEnc_Create fa09_LzmaEnc_Create
#define LzmaEnc_Destroy fa09_LzmaEnc_Destroy
#define LzmaEnc_Encode fa09_LzmaEnc_Encode
#define LzmaEnc_MemEncode fa09_LzmaEnc_MemEncode
#define LzmaEnc_SetProps fa09_LzmaEnc_SetProps
#define LzmaEnc_WriteProperties fa09_LzmaEnc_WriteProperties
#define LzmaEncode fa09_LzmaEncode
#define LzmaEncProps_GetDictSize fa09_LzmaEncProps_GetDictSize
#define LzmaEncProps_Init fa09_LzmaEncProps_Init
#define LzmaEncProps_Normalize fa09_LzmaEncProps_Normalize
#define ManualResetEvent_Create fa09_ManualResetEvent_Create
#define ManualResetEvent_CreateNotSignaled fa09_ManualResetEvent_CreateNotSignaled
#define MatchFinder_Construct fa09_MatchFinder_Construct
#define MatchFinder_Create fa09_MatchFinder_Create
#define MatchFinder_CreateVTable fa09_MatchFinder_CreateVTable
#define MatchFinder_Free fa09_MatchFinder_Free
#define MatchFinder_GetPointerToCurrentPos fa09_MatchFinder_GetPointerToCurrentPos
#define MatchFinder_Init fa09_MatchFinder_Init
#define MatchFinder_MoveBlock fa09_MatchFinder_MoveBlock
#define MatchFinder_NeedMove fa09_MatchFinder_NeedMove
#define MatchFinder_Normalize3 fa09_MatchFinder_Normalize3
#define MatchFinder_ReadIfRequired fa09_MatchFinder_ReadIfRequired
#define MatchFinder_ReduceOffsets fa09_MatchFinder_ReduceOffsets
#define MatchFinderMt_Construct fa09_MatchFinderMt_Construct
#define MatchFinderMt_Create fa09_MatchFinderMt_Create
#define MatchFinderMt_CreateVTable fa09_MatchFinderMt_CreateVTable
#define MatchFinderMt_Destruct fa09_MatchFinderMt_Destruct
#define MatchFinderMt_ReleaseStream fa09_MatchFinderMt_ReleaseStream
#define parse_LZMA fa09_parse_LZMA
#define Semaphore_Create fa09_Semaphore_Create
#define Semaphore_Release1 fa09_Semaphore_Release1
#define Semaphore_ReleaseN fa09_Semaphore_ReleaseN
#define Thread_Create fa09_Thread_Create

#endif
