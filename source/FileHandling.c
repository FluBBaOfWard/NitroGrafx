#include <nds.h>
#include <stdio.h>
#include <string.h>

#include "FileHandling.h"
#include "Main.h"
#include "Shared/EmuMenu.h"
#include "Shared/EmuSettings.h"
#include "Shared/FileHelper.h"
#include "Shared/AsmExtra.h"
#include "Gui.h"
#include "PCEngine.h"
#include "Equates.h"
#include "cueparser/CUEParser.h"
#include "cdrom.h"
#include "VCE.h"
#include "Gfx.h"
#include "io.h"

static const char *const folderName = "nitrografx";
static const char *const settingName = "settings.cfg";
static const char *const bramName = "nitrografx.brm";

bool biosLoaded = false;
bool hucardLoaded = false;

int cdReadPtr;
int cdIsBinCue;
char cdBuffer[0x2000];

static FILE *cdFile = NULL;
static int cdWritePtr;
static int cdDataLeft;
static int cdDatatrackMode;

ConfigData cfg;

static char cdGamePath[FILEPATH_MAX_LENGTH];

//---------------------------------------------------------------------------------
void applyConfigData(void) {
	emuSettings  = cfg.emuSettings & ~EMUSPEED_MASK; // Clear speed setting.
	sprCollision = cfg.sprites;
	gConfigSet   = cfg.config;
	gScalingSet  = cfg.display & 3;
	vceState.rgbYCbCr  = (cfg.display >> 3) & 1;
	gFlicker     = cfg.flicker & 1;
	gGammaValue  = cfg.gammaValue & 0x7;
	gColorValue  = (cfg.gammaValue >> 4) & 0x7;
	joyCfg       = (joyCfg &~ 0xFE000400) | ((cfg.controller & 1) << 10) | ((cfg.controller & 0xE) << 25) | ((cfg.controller & 0x80) << 24); // SwapAB, controller type & multitap.
	button3      = (cfg.controller >> 4) & 0x3;
	setJoyMapping();
	pauseEmulation = emuSettings & AUTOPAUSE_EMULATION;
}

void updateConfigData(void) {
	strcpy(cfg.magic, "cfg");
	cfg.emuSettings = emuSettings & ~EMUSPEED_MASK; // Clear speed setting.
//	cfg.dipSwitch0  = gDipSwitch0;
	cfg.sprites     = sprCollision;
	cfg.config      = gConfigSet;
	cfg.display     = (gScalingSet & 3) | ((vceState.rgbYCbCr & 1) << 3);
	cfg.flicker     = gFlicker & 1;
	cfg.gammaValue  = (gGammaValue & 0x7) | ((gColorValue & 0x7) << 4);
	cfg.controller  = ((joyCfg >> 10) & 1) | ((joyCfg >> 25) & 0x0E) | ((joyCfg >> 24) & 0x80) | ((button3 & 0x03) << 4);
}

void initSettings() {
	memset(&cfg, 0, sizeof(cfg));
	cfg.emuSettings = AUTOPAUSE_EMULATION | AUTOSLEEP_OFF;
	cfg.sprites     = 0x20;
	cfg.config      = 0x80; // Bios on
	cfg.display     = SCALED_ASPECT;
	cfg.flicker     = 1;
	cfg.gammaValue  = 0x40; // ColorValue = 4

	applyConfigData();
}

int loadSettings() {
	FILE *file;
	if (!findFolder(folderName)
		&& (file = fopen(settingName, "r"))) {
		int len = fread(&cfg, 1, sizeof(ConfigData), file);
		fclose(file);
		if (strstr(cfg.magic, "cfg") && len >= (sizeof(ConfigData)-FILEPATH_MAX_LENGTH)) {
			applyConfigData();
			settingsChanged = false;
			infoOutput("Settings loaded.");
			return 0;
		}
		updateConfigData();
		infoOutput("Error in settings file.");
	}
	else {
		infoOutput("Couldn't open file:");
		infoOutput(settingName);
	}
	return 1;
}

int saveSettings() {
	updateConfigData();

	FILE *file;
	if (!findFolder(folderName)
		&& (file = fopen(settingName, "w"))) {
		int len = fwrite(&cfg, 1, sizeof(ConfigData), file);
		fclose(file);
		if (len == sizeof(ConfigData)) {
			settingsChanged = false;
			infoOutput("Settings saved.");
			return 0;
		}
		infoOutput("Couldn't save settings.");
	}
	else {
		infoOutput("Couldn't open file:");
		infoOutput(settingName);
	}
	return 1;
}

int loadNVRAM() {
	return loadBRAM();
}
int loadBRAM() {
	FILE *file;

	if (findFolder(folderName)) {
		return 1;
	}
	if ((file = fopen(bramName, "r"))) {
		fread(pceSRAM, 1, sizeof(pceSRAM), file);
		fclose(file);
		return 0;
	}
	return 1;
}

void saveNVRAM() {
	saveBRAM();
}
void saveBRAM() {
	FILE *file;

	if (!gBramChanged) {
		return;
	}
	if (findFolder(folderName)) {
		return;
	}
	if ((file = fopen(bramName, "w"))) {
		fwrite(pceSRAM, 1, sizeof(pceSRAM), file);
		fclose(file);
		gBramChanged = 0;
	}
	else {
		infoOutput("Couldn't open file:");
		infoOutput(bramName);
	}
}

void loadState() {
	if (!loadDeviceState(folderName, false)) {
		while (EMUinput & KEY_A) {
			waitVBlank();
			getInput();
		}
		closeMenu();
	}
}

void saveState() {
	saveDeviceState(folderName);
}

int packState(void *statePtr) {
	return pcePackState(statePtr);
}
void unpackState(const void *statePtr) {
	pceUnpackState(statePtr);
}
int getStateSize(void) {
	return pceGetStateSize();
}

bool loadGame(const char *gameName) {
	if (gameName) {
		cls(0);
		drawText("   Please wait, loading.", 11, 0);
		gHwFlags &= ~(SCD_DEVICE|SCD_CARD|AC_CARD|SGX_DEVICE|LD_DEVICE);
		g_ROM_Size = loadPCEROM(ROM_Space, gameName, sizeof(ROM_Space));
		if (g_ROM_Size) {
			biosLoaded = false;
			cdInserted = 0;
			hucardLoaded = true;
			setEmuSpeed(0);
			loadCart();
			if (emuSettings & AUTOLOAD_STATE) {
				loadState();
			}
			powerIsOn = true;
			closeMenu();
			return false;
		}
	}
	return true;
}

void selectGame() {
	pauseEmulation = true;
	ui10();
	const char *gameName = browseForFileTypeInPath(FILEEXTENSIONS".zip", cfg.currentPath);
	strlcpy(cfg.currentPath, currentDir, sizeof(cfg.currentPath));
	if (loadGame(gameName)) {
		backOutOfMenu();
	}
}

void selectBios() {
	const char *biosName = browseForFileTypeInPath(FILEEXTENSIONS".zip", cfg.biosPath);
	cls(0);
	if (biosName) {
		strlcpy(cfg.biosPath, currentDir, sizeof(cfg.biosPath));
		strlcat(cfg.biosPath, "/", sizeof(cfg.biosPath));
		strlcat(cfg.biosPath, biosName, sizeof(cfg.biosPath));
		biosLoaded = false;
	}
}

bool isEncryptedRom(const void *src, const char *fPath) {
	if (strstr(fPath, "(U)") || strstr(fPath, "(USA)")) {
		u8 nec[5] = " NEC ";
		// Encrypted " NEC ".
		u8 key[5] = { 0x04, 0x72, 0xA2, 0xC2, 0x04};
		if (memmem_(src, 0x20, &nec, sizeof(nec))) {
			return false;
		}
		if (memmem_(src, 0x20, &key, sizeof(key))) {
			return true;
		}
		if (memmem_(src, 0x80, &nec, sizeof(nec))) {
			return false;
		}
		if (memmem_(src, 0x80, &key, sizeof(key))) {
			return true;
		}
		if (memmem_(src, 0x2000, &key, sizeof(key))) {
			return true;
		}
	}
	return false;
}

void descrambleROM() {
	mirrorBytes(ROM_Space, g_ROM_Size);
	loadCart();
}

int loadPCEROM(void *dest, const char *fName, const int maxSize) {
	int size = loadROM(dest, fName, maxSize);
	if ((size & 0x3FF) == 0x200) {
		size -= 0x200;
		infoOutput("Useless header, relocating ROM.");
		memcpy(dest, dest+0x200, size);
	}
	if (isEncryptedRom(dest, fName)) {
		infoOutput("ROM Descrambled.");
		mirrorBytes(dest, size);
	}
	return size;
}

int loadBIOS(void *dest, const char *fPath, const int maxSize) {
	char tempString[FILEPATH_MAX_LENGTH];
	char *sPtr;

	strcpy(tempString, fPath);
	if ((sPtr = strrchr(tempString, '/'))) {
		sPtr[0] = 0;
		sPtr += 1;
		chdir("/");
		chdir(tempString);
		g_ROM_Size = loadPCEROM(dest, sPtr, maxSize);
		return g_ROM_Size;
	}
	return 0;
}

int loadUSBIOS(void) {
	if (loadBIOS(biosSpace, cfg.biosPath, sizeof(biosSpace))) {
		g_BIOSBASE = biosSpace;
		biosLoaded = true;
		return 1;
	}
	g_BIOSBASE = 0;
	return 0;
}

void selectCDROM() {
	char fileExt[8];

	pauseEmulation = 1;
	ui10();
	const char *cdName = browseForFileTypeInPath(".iso.cue", cfg.currentCDPath);
	strlcpy(cfg.currentCDPath, currentDir, sizeof(cfg.currentCDPath));
	if (cdName) {
		getFileExtension(fileExt, cdName);
		if (strstr(fileExt, ".cue")) {
			CD_ConvertCueFile(cdName);
			cdIsBinCue = 1;
		}
		else {
			strcpy(cdGamePath, cdName);
			cdDatatrackMode = 4;
			cdIsBinCue = 0;
		}
		if (cdFile) {
			fclose(cdFile);
			cdFile = NULL;
		}
		if ((cdFile = fopen(cdGamePath, "r"))) {
			cdInserted = 1;
			fseek(cdFile, 0, SEEK_END);
			cdFileSize = ftell(cdFile);
			fseek(cdFile, 0, SEEK_SET);
			if (!biosLoaded) {
				loadUSBIOS();
			}
			if (biosLoaded) {
				setEmuSpeed(0);
				loadCart();
				if (emuSettings & AUTOLOAD_STATE) {
					loadState();
				}
				powerIsOn = true;
				closeMenu();
				return;
			}
			else {
				infoOutput("Couldn't load BIOS:");
				infoOutput(cfg.biosPath);
			}
		}
		else {
			infoOutput("Couldn't open CD file:");
			infoOutput(cdGamePath);
			cdInserted = 0;
		}
	}
	backOutOfMenu();
}

//---------------------------------------------------------------------------------

int CD_ReadByte() {
	int i = 0;

	if (cdDataLeft == 0) {
		if (cdDatatrackMode == 8) {
			fread(cdBuffer, 1, 2352, cdFile);
		}
		else {
			fread(&cdBuffer[16], 1, 2048, cdFile);
		}
		cdDataLeft = 2048;
	}
	i = cdBuffer[2064-cdDataLeft];
	cdDataLeft--;
	return i;
}

int CD_FetchAudio(int len, char *dest) {
	int i;
	for (i = 0; i < len; i++) {
		dest[i] = cdBuffer[(cdReadPtr & (sizeof(cdBuffer)-1))];
		cdReadPtr++;
	}
	return len;
}

int CD_FetchAudioSample(void) {
	int *ptr;
	ptr = (int *)&cdBuffer[(cdReadPtr & (sizeof(cdBuffer)-4))];
	return *ptr;
}

void CD_FillBuffer(void) {
	int ptr, len, i, dLen;
	int left = 0xC00;

	while ( (len = cdReadPtr+sizeof(cdBuffer)-cdWritePtr) > 0) {
		if (len > left) {
			len = left;
		}
		ptr = (cdWritePtr & (sizeof(cdBuffer)-1));
		if ((len+ptr) > sizeof(cdBuffer)) {
			len = sizeof(cdBuffer) - ptr;
		}
		dLen = fread(&cdBuffer[ptr], 1, len, cdFile);
		left -= dLen;
		if (len > dLen) {
			ptr += dLen;
			dLen = len - dLen;
			for (i = 0; i < dLen; i++) {
				cdBuffer[ptr++] = 0;
			}
		}
		cdWritePtr += len;
		if (left <= 0) {
			return;
		}
	}
}

void CD_SeekPos(int pos) {
	fseek(cdFile, pos, SEEK_SET);
	cdDataLeft = 0;
}

void CD_ResetBuffer(void) {
	cdReadPtr = 0;
	cdWritePtr = 0;
}

void CD_ConvertCueFile(const char *fName) {
	int i, val = 0;
	const char *binName;

	CueSheet *cs = readCue(fName);
	if ((binName = strrchr(cs->file, '\\')) || (binName = strrchr(cs->file, '/'))) {
		binName += 1;
	}
	else {
		binName = cs->file;
	}
	strlcpy(cdGamePath, binName, sizeof(cdGamePath));

	strcpy(cdRomToc.magic, "TGCD0100");
	cdRomToc.padding0 = 0;
	cdRomToc.trackCount = cs->trackCount;

	for (i = 0; i < cs->trackCount; i++) {
		CD_TRACK *track = &cdRomToc.tracks[i];
		if (cs->tracks[i].mode == TRK_MODE_AUDIO) {
			track->mode = 0;
		}
		else if (cs->tracks[i].mode == TRK_MODE_MODE1_2352) {
			cdDatatrackMode = track->mode = 8;
		}
		else {
			cdDatatrackMode = track->mode = 4;
		}
		val = cs->tracks[i].LBA;
		track->LBA0 = (val>>16);
		track->LBA1 = (val>>8);
		track->LBA2 = val;

		track->start = cs->tracks[i].start;
	}
	free(cs);
}
