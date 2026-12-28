#ifndef LUNA_UI_NEXUS_ATMOSPHERE_H
#define LUNA_UI_NEXUS_ATMOSPHERE_H

#include <stdint.h>

/* Separate background camera; never transforms library or menu geometry. */
int uiNexusAtmospherePrepare(void);
int uiNexusAtmosphereActive(void);
void uiNexusAtmosphereRelease(void);
void uiNexusAtmosphereOptions(float progress);
void uiNexusAtmosphereMenu(float x,float y,float depth);
int uiNexusAtmosphereDraw(uint32_t now);

#endif
