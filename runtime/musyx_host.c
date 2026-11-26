/* What MusyX's PC backend expects from its host (PartyBoard), with nothing behind it: diagnostic hooks
   (include/port/audio_lifetime.h) and the THP movie audio mixer. */
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

void PartyBoard_AudioBankLoad(const void* sdir, const void* base, size_t size, int32_t groupId) {
    (void)sdir; (void)base; (void)size; (void)groupId;
}
void PartyBoard_AudioBankVisible(const void* sdir) { (void)sdir; }
void PartyBoard_AudioSampleStore(const void* addr, size_t length) { (void)addr; (void)length; }
void PartyBoard_AudioSampleIdentify(const void* addr, uint32_t sampleId) { (void)addr; (void)sampleId; }
void PartyBoard_AudioSampleFree(const void* addr) { (void)addr; }
void PartyBoard_AudioVoiceDetachedForFree(uint32_t voice, const void* addr) { (void)voice; (void)addr; }
void PartyBoard_AudioBankReleaseRequest(const void* sdir, int32_t groupId) { (void)sdir; (void)groupId; }
void PartyBoard_AudioBankFree(const void* sdir, const void* base) { (void)sdir; (void)base; }
void PartyBoard_AudioVoiceStart(uint32_t voice, const void* addr, uint32_t smpId, uint8_t compType, uint32_t length) {
    (void)voice; (void)addr; (void)smpId; (void)compType; (void)length;
}
void PartyBoard_AudioVoiceStopRequest(uint32_t voice) { (void)voice; }
void PartyBoard_AudioVoiceStopped(uint32_t voice, const char* why) { (void)voice; (void)why; }
void PartyBoard_AudioIrqTick(void) {}
void PartyBoard_AudioNoteSampleRead(uint32_t voice, const void* addr) { (void)voice; (void)addr; }

/* shortcut: THP movie sound is not mixed in yet (the game's THP player feeds AI, which is silent). */
void HuTHPPCM16Mix(int16_t* destination, uint32_t frames) { (void)destination; (void)frames; }

