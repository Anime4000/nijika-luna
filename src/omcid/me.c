// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * The classes of ITU-T G.988 that this ONU knows. For each attribute: the size in bytes,
 * then what the OLT may do: r read, w read and write, c also in a Create, s read and in a
 * Create but no Set, t a table with rows of this size.
 *
 * The private classes of the vendors are in presets/vendor-me.tsv.
 */
#include <string.h>
#include "omcid.h"

static struct class classes[] = {
	{ 2, BY_ONU, "ONU data", "1w" },
	{ 5, BY_ONU, "Cardholder", "1r 1w 1w 20w 20r 1r 1w 1w 1w" },
	{ 6, BY_ONU, "Circuit pack", "1r 1r 8r 14r 4r 1w 1r 1w 20r 1w 1r 1r 1r 4w" },
	{ 7, BY_ONU, "Software image", "14r 1r 1r 1r 25r 16r" },
	{ 11, BY_ONU, "PPTP Ethernet UNI", "1w 1r 1w 1w 1w 1r 1r 2w 1w 2w 1w 1w 1w 1w 1w" },
	{ 24, BY_OLT, "Ethernet PM", "1r 2c 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r" },
	{ 45, BY_OLT, "MAC bridge service profile", "1c 1c 1c 2c 2c 2c 2c 1c 1c 4c" },
	{ 46, BY_PARENT, "MAC bridge configuration data", "6r 2r 8r 4r 1r 2r 2r 2r" },
	{ 47, BY_OLT, "MAC bridge port", "2c 1c 1c 2c 2c 2c 1c 1c 1c 6r 2w 2w 1c" },
	{ 48, BY_PARENT, "MAC bridge port designation", "24r 1r" },
	{ 49, BY_PARENT, "MAC bridge port filter table", "8wt" },
	{ 50, BY_PARENT, "MAC bridge port table", "8rt" },
	{ 51, BY_OLT, "MAC bridge PM", "1r 2c 4r" },
	{ 52, BY_OLT, "MAC bridge port PM", "1r 2c 4r 4r 4r 4r 4r" },
	{ 53, BY_ONU, "PPTP POTS UNI", "1w 2w 1w 1w 1w 1w 1w 1w 1r 1r 2w" },
	{ 58, BY_OLT, "Voice service profile", "1c 2c 2c 1c 2c 2c 2c 2c 2c 20wt 7wt 5wt 7wt 2c" },
	{ 78, BY_OLT, "VLAN tagging operation", "1c 2c 1c 1c 2c" },
	{ 79, BY_PARENT, "MAC bridge port filter preassign",
	  "1w 1w 1w 1w 1w 1w 1w 1w 1w 1w" },
	{ 84, BY_OLT, "VLAN tagging filter data", "24c 1c 1c" },
	{ 89, BY_OLT, "Ethernet PM 2", "1r 2c 4r" },
	{ 130, BY_OLT, "802.1p mapper", "2c 2c 2c 2c 2c 2c 2c 2c 2c 1c 24w 1c 1c" },
	{ 131, BY_ONU, "OLT-G", "4w 20w 14w 14w" },
	{ 133, BY_ONU, "ONU power shedding", "2w 2w 2w 2w 2w 2w 2w 2w 2w 2w 2r" },
	{ 134, BY_ONU, "IP host", "1w 6r 25w 4w 4w 4w 4w 4w 4r 4r 4r 4r 4r 25r 25r 2w" },
	{ 135, BY_OLT, "IP host PM", "1r 2c 4r 4r 2r 2r 2r 2r" },
	{ 136, BY_OLT, "TCP/UDP configuration", "2c 1c 1c 2c" },
	{ 137, BY_OLT, "Network address", "2c 2c" },
	{ 138, BY_ONU, "VoIP configuration", "1r 1w 4r 1w 2w 1r 1w 25r" },
	{ 139, BY_OLT, "VoIP voice CTP", "2c 2c 2c 1c" },
	{ 140, BY_OLT, "Call control PM", "1r 2c 4r 4r 4r 4r 4r" },
	{ 141, BY_ONU, "VoIP line status", "2r 1r 1r 2r 2r 25r 25r" },
	{ 142, BY_OLT, "VoIP media profile", "1c 2c 1c 1c 1c 1c 1c 1c 1c 1c 1c 1c 1c 1c 1c 2c" },
	{ 143, BY_OLT, "RTP profile", "2c 2c 1c 1c 1c 1c 1c" },
	{ 144, BY_OLT, "RTP PM", "1r 2c 4r 4r 4r 4r 4r 4r" },
	{ 145, BY_OLT, "Network dial plan", "2r 2s 2c 2c 1c 30wt" },
	{ 146, BY_OLT, "VoIP application profile", "1c 1c 2c 2c 1c 2c 2c 2c" },
	{ 147, BY_OLT, "VoIP feature codes", "5w 5w 5w 5w 5w 5w 5w 5w 5w 5w 5w 5w" },
	{ 148, BY_OLT, "Authentication method", "1w 25w 25w 25w 25w" },
	{ 150, BY_OLT, "SIP agent", "2c 2c 4c 4c 2w 4w 4w 2c 1r 2c 4c 5wt 1c 1c 2c" },
	{ 151, BY_OLT, "SIP agent PM", "1r 2c 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r" },
	{ 152, BY_OLT, "SIP call PM", "1r 2c 4r 4r 4r 4r 4r" },
	{ 153, BY_OLT, "SIP user", "2c 2c 25w 2c 2c 4c 2c 2c 2c 2c 1w 1w" },
	{ 155, BY_OLT, "MGC configuration", "2c 2c 2c 1c 1c 2w 2c 2w 25w 4c 2c" },
	{ 157, BY_OLT, "Large string",
	  "1w 25w 25w 25w 25w 25w 25w 25w 25w 25w 25w 25w 25w 25w 25w 25w" },
	{ 171, BY_OLT, "Extended VLAN", "1c 2r 2w 2w 1w 16wt 2c 24w" },
	{ 256, BY_ONU, "ONU-G", "4r 14r 8r 1r 1r 1w 1w 1r 1r 24r 12r 1w 2r" },
	{ 257, BY_ONU, "ONU2-G", "20r 1r 2r 1r 1w 2r 1r 1r 2r 4r 2r 1w 2r 2w" },
	{ 262, BY_ONU, "T-CONT", "2w 1r 1w" },
	{ 263, BY_ONU, "ANI-G", "1r 2r 2w 1r 1r 1w 1w 1w 1w 2r 1w 1w 2r 2r 1w 1w" },
	{ 264, BY_ONU, "UNI-G", "2w 1w 1r 2w 2w" },
	{ 266, BY_OLT, "GEM interworking point", "2c 1c 2c 2c 1r 1r 2c 1w" },
	{ 267, BY_OLT, "GEM port PM (old)", "1r 2c 4r 4r 5r 5r 5r 4r" },
	{ 268, BY_OLT, "GEM port", "2c 2c 1c 2c 2c 1r 2c 1r 2c 1c" },
	{ 272, BY_OLT, "GAL Ethernet profile", "2c" },
	{ 273, BY_OLT, "Threshold data 1", "4c 4c 4c 4c 4c 4c 4c" },
	{ 274, BY_OLT, "Threshold data 2", "4c 4c 4c 4c 4c 4c 4c" },
	{ 276, BY_OLT, "GAL Ethernet PM", "1r 2c 4r" },
	{ 277, BY_ONU, "Priority queue", "1r 2r 2w 2w 2w 4w 2w 1w 2w 4w 2w 2w 8w 2w 1w 1w" },
	{ 278, BY_ONU, "Traffic scheduler", "2w 2r 1w 1w" },
	{ 280, BY_OLT, "Traffic descriptor", "4c 4c 4c 4c 1c 1c 1c 1c" },
	{ 281, BY_OLT, "Multicast GEM point", "2c 1c 2c 2c 1r 1r 2c 1c 12wt 24wt" },
	{ 287, BY_ONU, "OMCI", "2rt 1rt" },
	{ 296, BY_OLT, "Ethernet PM 3", "1r 2c 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r" },
	{ 309, BY_OLT, "Multicast operations profile",
	  "1c 1c 1c 2c 1c 4c 24wt 24wt 10rt 1c 4c 4c 4c 4w 1w 3c" },
	{ 310, BY_OLT, "Multicast subscriber", "1c 2c 2c 4c 1c 20wt 22wt" },
	{ 311, BY_OLT, "Multicast subscriber monitor", "1c 4r 4r 4r 24rt 58rt" },
	{ 312, BY_OLT, "FEC PM", "1r 2c 4r 4r 4r 4r 2r" },
	{ 321, BY_OLT, "Ethernet frame PM down",
	  "1r 2c 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r" },
	{ 322, BY_OLT, "Ethernet frame PM up",
	  "1r 2c 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r" },
	{ 329, BY_ONU, "VEIP", "1w 1r 25w 2w 2r" },
	{ 334, BY_OLT, "Ethernet frame extended PM",
	  "1r 16c 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r 4r" },
	{ 340, BY_ONU, "TR-069 management server", "1w 2w 2w" },
	{ 341, BY_OLT, "GEM port PM", "1r 2c 4r 4r 8r 8r 4r" },
#include "vendor_me.h"
};
#define CLASSES (sizeof(classes) / sizeof(classes[0]))

void classes_init(void)
{
	struct class *c;

	for (c = classes; c < classes + CLASSES; c++) {
		const char *t = c->text;
		u16 at = 0;
		int a = 0;

		while (*t) {
			unsigned int n = 0;

			while (*t >= '0' && *t <= '9')
				n = n * 10 + (unsigned int)(*t++ - '0');
			a++;
			c->size[a] = (u8)n;
			c->at[a] = at;
			c->flags[a] = A_READ;
			for (; *t && *t != ' '; t++) {
				if (*t == 'w' || *t == 'c')
					c->flags[a] |= A_WRITE;
				if (*t == 'c' || *t == 's')
					c->flags[a] |= A_CREATE;
				if (*t == 't')
					c->flags[a] |= A_TABLE;
			}
			while (*t == ' ')
				t++;
			if (!(c->flags[a] & A_TABLE))
				at = (u16)(at + n);
		}
		c->attrs = (u8)a;
		c->bytes = at;
	}
}

struct class *class_next(const struct class *c)
{
	size_t i = c ? (size_t)(c - classes) + 1 : 0;

	for (; i < CLASSES; i++)
		if (!classes[i].vendor || (private_classes && !strcmp(classes[i].vendor, ont->vendor)))
			return &classes[i];
	return NULL;
}

struct class *class_find(u16 id)
{
	struct class *c = NULL;

	while ((c = class_next(c)))
		if (c->id == id)
			return c;
	return NULL;
}
