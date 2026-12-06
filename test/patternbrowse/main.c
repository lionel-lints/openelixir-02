/*
 * Pattern page browsing test (host): the real pattern page (menu.c, buttonHandler.c, ledHandler.c,
 * projectBrowse.c), preset manager and sequencer, on a copy of an SD card (SDROOT, fatfs_host.c).
 *
 * A pattern of another project is loaded into an empty slot of the own project and plays there as
 * unsaved changes; then the pattern page is browsed (encoder, bank and step buttons, the project
 * list, the own list). After each action the sequencer runs on for 10 s: the borrowed pattern must
 * still be the one playing, with hits, unless the action is meant to load another pattern.
 *
 *   patternbrowse <own project> <other project>
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "stm32f7xx_hal.h"
#include "buttonHandler.h"
#include "menu/menu.h"
#include "menu/projectBrowse.h"
#include "Preset/PresetManager.h"
#include "Soundengine/Sequencer/sequencer.h"

extern volatile uint32_t systick_ticks;
extern uint8_t menu_activePage;
extern uint8_t menu_activePatternBank;
extern uint8_t menu_playedPattern;
void seq_tick(void);
void buttonHandler_setMode(uint8_t mode);
uint8_t menu_getPatternCursor(void);

//the peripheral and core register ranges as plain memory (the LEDs, timers; as test/engine)
static void mapPeripherals(void)
{
	const struct { uintptr_t base; size_t size; } regions[] = { { 0x40000000u, 0x20000000u }, { 0xE0000000u, 0x00100000u } };
	for(unsigned i = 0; i < sizeof(regions) / sizeof(regions[0]); i++)
		if(mmap((void*)regions[i].base, regions[i].size, PROT_READ | PROT_WRITE,
				MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != (void*)regions[i].base)
		{
			perror("mmap peripheral region");
			exit(2);
		}
}

//------------------------------------------------------------------ time and sound
static uint32_t ms;
uint32_t HAL_GetTick(void) { return ms; }
static unsigned hits;
void voiceControl_noteOn(uint8_t voice, uint8_t note, uint8_t vel) { (void)voice; (void)note; (void)vel; hits++; }
void voiceControl_noteOff(uint8_t voice) { (void)voice; }
//the sequencer on every system tick (0.25 ms), the preset autosave timer every ms
static void run(uint32_t duration)
{
	for(uint32_t t = 0; t < duration; t++)
	{
		for(int k = 0; k < 4; k++) { systick_ticks++; seq_tick(); }
		ms++;
		preset_processTimer();
	}
}

//------------------------------------------------------------------ buttons and encoder
static const uint8_t seqButton[16] = { BUT_SEQ1, BUT_SEQ2, BUT_SEQ3, BUT_SEQ4, BUT_SEQ5, BUT_SEQ6, BUT_SEQ7,
		BUT_SEQ8, BUT_SEQ9, BUT_SEQ10, BUT_SEQ11, BUT_SEQ12, BUT_SEQ13, BUT_SEQ14, BUT_SEQ15, BUT_SEQ16 };
static void press(uint8_t button) { buttonHandler_buttonPressed(button); buttonHandler_buttonReleased(button); run(20); }
static void step(uint8_t slot) { press(seqButton[slot % 16]); }	//(of the bank shown)
static void turn(int8_t inc) { menu_parseEncoder(inc, 0); run(5); }
static void click(void) { menu_parseEncoder(0, 1); run(5); menu_parseEncoder(0, 0); run(5); }
static void openPatternPage(void) { buttonHandler_setMode(SELECT_MODE_PATTERN); menu_switchPage(PATTERN_LOAD_PAGE); run(20); }
static void leavePatternPage(void) { buttonHandler_setMode(SELECT_MODE_VOICE); menu_switchPage(VOICE1_PAGE); run(20); }
//the cursor up to "Change Project" (above slot 1), the project list, to project p, chosen
static void changeProject(uint8_t p)
{
	for(int i = 0; i < 70; i++) turn(-1);
	click();
	while(projectBrowse.projectSel != p) turn(projectBrowse.projectSel < p ? 1 : -1);
	click();
}

//------------------------------------------------------------------ checks
static uint32_t fingerprint(uint8_t p)
{
	uint32_t h = 2166136261u;
	const uint8_t* parts[] = { (const uint8_t*)seq_patternSet.seq_subStepPattern[p], (const uint8_t*)seq_patternSet.seq_stepTiming[p],
			(const uint8_t*)seq_patternSet.length[p] };
	const size_t sizes[] = { sizeof(seq_patternSet.seq_subStepPattern[p]), sizeof(seq_patternSet.seq_stepTiming[p]), sizeof(seq_patternSet.length[p]) };
	for(int i = 0; i < 3; i++)
		for(size_t k = 0; k < sizes[i]; k++) { h ^= parts[i][k]; h *= 16777619u; }
	for(int bar = 0; bar < NUM_BARS; bar++)
		for(int t = 0; t < NUM_TRACKS; t++) { h ^= seq_patternSet.seq_mainSteps[bar][p][t]; h *= 16777619u; }
	return h;
}
static int failures;
static uint32_t playing;	//fingerprint of the pattern that must be playing
//after an action: 10 s on; the same pattern must play, with hits
static void expectStillPlaying(const char* action)
{
	run(10000);
	hits = 0;
	run(4000);
	const uint32_t now = fingerprint(seq_activePattern);
	const int ok = now == playing && hits > 0;
	printf("%s %-58s (slot %2u, %3u hits in 4 s%s)\n", ok ? "ok  " : "FAIL", action, seq_activePattern + 1, hits,
			now == playing ? "" : ", another pattern");
	if(!ok) failures++;
}

static int lit[2] = { -1, -1 }, unlit = -1, ownEmpty, otherProject, ownProject;
//a pattern with a step within its track's length (seq_patternHasSteps also counts the bars after it)
static int playsSteps(uint8_t p)
{
	for(uint8_t t = 0; t < NUM_TRACKS; t++)
	{
		const uint8_t len = seq_patternSet.length[p][t] ? seq_patternSet.length[p][t] : 16;
		for(uint8_t st = 0; st < len; st++)
			if(seq_isMainStepActive(t, st, p) && (seq_patternSet.seq_subStepPattern[p][t][st].volume & STEP_VOLUME_MASK)) return 1;
	}
	return 0;
}
static void showBank(int bank) { while(menu_activePatternBank != bank) press(menu_activePatternBank < bank ? BUT_PAGE_UP : BUT_PAGE_DOWN); }
//the state each action starts from: the own empty slot playing the other project's first pattern
//(as unsaved changes), the pattern page open on the other project's list
static void borrow(void)
{
	leavePatternPage();
	openPatternPage();
	if(seq_activePattern != ownEmpty)
	{
		showBank(ownEmpty / 16);
		step((uint8_t)ownEmpty);
		run(10000);
	}
	changeProject((uint8_t)otherProject);
	showBank(lit[0] / 16);
	step((uint8_t)lit[0]);
	run(10000);
	if(!preset_isOtherPatternLoaded() || seq_activePattern != ownEmpty || !seq_patternHasSteps(seq_activePattern))
	{
		printf("FAIL setting up: slot %d of project %d isn't playing in slot %d\n", lit[0] + 1, otherProject, ownEmpty + 1);
		exit(1);
	}
	playing = fingerprint(seq_activePattern);
}
static void expectReplaced(const char* action, int borrowed)
{
	run(10000);
	const uint32_t now = fingerprint(seq_activePattern);
	hits = 0;
	run(4000);
	//(another own slot: it must play instead; its own hits don't matter)
	const int ok = now != playing && preset_isOtherPatternLoaded() == borrowed && (hits > 0 || !borrowed);
	printf("%s %-58s (slot %2u, %3u hits in 4 s)\n", ok ? "ok  " : "FAIL", action, seq_activePattern + 1, hits);
	if(!ok) failures++;
}

int main(int argc, char** argv)
{
	if(argc != 3) { fprintf(stderr, "usage: %s <own project> <other project>\n", argv[0]); return 2; }
	const uint8_t own = (uint8_t)atoi(argv[1]), other = (uint8_t)atoi(argv[2]);
	mapPeripherals();
	menu_init();
	buttonHandler_init();
	seq_init();
	if(preset_loadProject(own, 1) != FR_OK) { fprintf(stderr, "can't load project %u\n", own); return 2; }
	//(as the boot in main.c)
	menu_loadedPresetNr[CURRENT_PROJECT] = menu_selectedPresetNr[SAVE_TYPE_PROJECT] = own;
	seq_setBpm(120);
	run(100);

	//an empty slot of the own project plays (it will hold the borrowed pattern)
	int empty = -1;
	for(int s = 0; s < NUM_PATTERN && empty < 0; s++) if(!seq_patternHasSteps((uint8_t)s)) empty = s;
	if(empty < 0) { fprintf(stderr, "project %u has no empty slot\n", own); return 2; }
	openPatternPage();
	for(int i = 0; i < empty / 16; i++) press(BUT_PAGE_UP);
	step((uint8_t)empty);
	seq_setRunning(1);
	run(10000);
	printf("project %u, playing its empty slot %d; borrowing from project %u\n", own, empty + 1, other);

	//another project's list: its first two slots with steps, an empty slot in its first bank
	changeProject(other);
	for(int s = 0; s < NUM_PATTERN; s++)
	{
		if(projectBrowse_patternHasSteps((uint8_t)s)) { if(lit[0] < 0) lit[0] = s; else if(lit[1] < 0) lit[1] = s; }
		else if(unlit < 0 && s / 16 == 0) unlit = s;
	}
	if(lit[1] < 0 || unlit < 0) { fprintf(stderr, "project %u needs 2 patterns and an empty slot in bank 1\n", other); return 2; }
	ownEmpty = empty;
	otherProject = other;
	ownProject = own;

	//each action starts from the borrowed pattern playing, in the other project's list
	borrow(); expectStillPlaying("borrowed pattern plays");
	borrow();
	for(int i = 0; i < 64; i++) turn(1);
	for(int i = 0; i < 64; i++) turn(-1);
	expectStillPlaying("encoder through the other project's list");
	borrow();
	press(BUT_PAGE_UP); press(BUT_PAGE_UP); press(BUT_PAGE_DOWN); press(BUT_PAGE_DOWN);
	expectStillPlaying("bank buttons in the other project");
	borrow();
	showBank(unlit / 16);
	step((uint8_t)unlit);
	expectStillPlaying("step button on an empty slot of the other project");
	borrow();
	while(menu_getPatternCursor() != (uint8_t)unlit) turn(menu_getPatternCursor() < unlit ? 1 : -1);
	click();
	expectStillPlaying("encoder click on an empty slot of the other project");
	borrow();
	for(int i = 0; i < 70; i++) turn(-1);
	click();
	turn(1); turn(1);
	step(0); step(5); press(BUT_PAGE_UP);
	click();
	expectStillPlaying("step and bank buttons while the project list is shown");
	borrow();
	changeProject(own);
	expectStillPlaying("back to the own project's list");
	borrow();
	changeProject(own);
	for(int i = 0; i < 64; i++) turn(1);
	for(int i = 0; i < 64; i++) turn(-1);
	expectStillPlaying("encoder through the own list");
	borrow();
	changeProject(own);
	showBank(empty / 16);
	step((uint8_t)empty);
	expectStillPlaying("step button of the playing slot (own list)");
	borrow();
	changeProject(own);
	while(menu_getPatternCursor() != (uint8_t)empty) turn(menu_getPatternCursor() < empty ? 1 : -1);
	click();
	expectStillPlaying("encoder click on the playing slot (own list)");
	borrow();
	leavePatternPage();
	openPatternPage();
	expectStillPlaying("pattern page closed and opened again");

	//controls: loading another pattern of the other project, or another own slot, does replace it
	borrow();
	showBank(lit[1] / 16);
	step((uint8_t)lit[1]);
	expectReplaced("control: another pattern of the other project loads", 1);
	borrow();
	changeProject(own);
	int ownLit = -1;
	for(int s = 0; s < NUM_PATTERN && ownLit < 0; s++) if(s != empty && playsSteps((uint8_t)s)) ownLit = s;
	showBank(ownLit / 16);
	step((uint8_t)ownLit);
	expectReplaced("control: another own slot plays", 0);

	printf("pattern browsing: %s\n", failures ? "FAILED" : "all checks pass");
	return failures ? 1 : 0;
}
