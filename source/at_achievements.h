/* Project Kida achievements: the list, shared by the game (at_achievements.c) and the launcher.
 * LGPL-2.1-or-later. Original author code.
 *
 * Kept in achievements.ini next to launcher.ini, in the game folder:
 *   [achievements] <id>=<unlock time, Unix seconds>   (absent or 0 = locked)
 *   [progress]     green=<bit set: a level's green crystal found, bit = level number 2..14>,
 *                  lives=<the same for the hidden extra lives>
 * and mirrored to achievements.json there (id, name, description, points, unlocked) for other
 * launchers. Crystals count across every save: one found in any game counts for good.
 *
 * Points follow the effort: 5 for the first steps, 10 for each level, 25 and 50 for crystal
 * hunting, 50 for the end of the story. 255 in all (the achievements site takes 5, 10, 25 or 50).
 *
 * Names are drawn on the pop-up card on one line: keep them under about 26 letters.
 * Descriptions: one line for the launcher. */
#ifndef AT_ACHIEVEMENTS_H
#define AT_ACHIEVEMENTS_H

typedef struct { const char *id, *name, *desc; int points; int progress_goal; } AtAchievement;

/* The levels in story order (level numbers 2..14); AT_A_LEVEL_FIRST + (level - 2). */
enum {
    AT_A_MANSION, AT_A_ULYSSES, AT_A_LEVIATHAN, AT_A_COVE, AT_A_ICE, AT_A_FIRE, AT_A_TRUCK,
    AT_A_OUTER, AT_A_INNER, AT_A_SWIM, AT_A_TREACHERY, AT_A_AKTIRAK, AT_A_SAVE_KIDA,
    AT_A_GREEN_1, AT_A_GREEN_7, AT_A_GREEN_ALL, AT_A_EXTRA_LIFE, AT_A_CHARGED,
    AT_A_COUNT
};
#define AT_A_LEVEL_FIRST AT_A_MANSION
#define AT_GREEN_GOAL 13          /* the game's own count for the Model Viewer */

static const AtAchievement at_achievements[AT_A_COUNT] = {
    {"mansion",    "WHITMORE'S TRAINING",  "Finish Whitmore's Mansion: every one of his tasks.", 5, 0},
    {"ulysses",    "ABANDON SHIP",         "Escape the Ulysses.", 10, 0},
    {"leviathan",  "THE LEVIATHAN",        "Survive the Leviathan Attack.", 10, 0},
    {"cove",       "SAFE HARBOUR",         "Get through the Cove.", 10, 0},
    {"ice",        "TRIAL BY ICE",         "Pass the Ice Trial.", 10, 0},
    {"fire",       "TRIAL BY FIRE",        "Pass the Fire Trial.", 10, 0},
    {"truck",      "FULL THROTTLE",        "Finish the Truck Escape.", 10, 0},
    {"outer",      "THE OUTER CITY",       "Find your way through Outer Atlantis.", 10, 0},
    {"inner",      "HEART OF THE CITY",    "Find your way through Inner Atlantis.", 10, 0},
    {"swim",       "HOLD YOUR BREATH",     "Finish the Secret Swim.", 10, 0},
    {"treachery",  "BETRAYED",             "Get through Treachery.", 10, 0},
    {"aktirak",    "TAKE TO THE SKIES",    "Finish the Aktirak Flight.", 10, 0},
    {"save_kida",  "THE LOST EMPIRE",      "Save Kida and finish the story.", 50, 0},
    {"green_1",    "A GREEN CRYSTAL",      "Find a level's hidden green crystal.", 5, 0},
    {"green_7",    "CRYSTAL SEEKER",       "Find the green crystals of 7 levels.", 25, 7},
    {"green_all",  "KEEPER OF THE CRYSTALS", "Find all 13 green crystals: the Model Viewer opens in Special Features.", 50, AT_GREEN_GOAL},
    {"extra_life", "ONE MORE LIFE",        "Find a hidden extra life.", 5, 0},
    {"charged",    "CRYSTAL CHARGED",      "Combine a weapon with a crystal: Milo's boomerang or Kida's staff.", 5, 0},
};

#endif
