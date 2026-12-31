#ifndef SCEMU_HOST_PRODUCT_H
#define SCEMU_HOST_PRODUCT_H

//! \file
//! What the front ends are called, and which of the library's models they offer.

#include <stdbool.h>
#include <string.h>
#include "scemu/scemu.h"

#define PRODUCT_NAME "scemu"
#define PRODUCT_GUI "scgui"
#define PRODUCT_PROFILE_KEY "profile"
#define PRODUCT_PLUGIN_ID "net.superctr.sound-carcass."

namespace scemu::host
{

//! The models this product keeps back from scgui and the plugin, by name, until it offers them (scemu-cli takes any
//! emulated model); the list ends at a null.
static const char *const HELD[] = { "jd990", "wsad", "wssr", nullptr };

//! Whether the front ends offer the model: emulated, and not on the list of those held back.
static inline bool product_offers(const scemu_model_info_t *info)
{
	if (!info || !info->emulated)
		return false;
	for (const char *const *held = HELD; *held; held++)
		if (!strcmp(info->name, *held))
			return false;
	return true;
}

}

#endif
