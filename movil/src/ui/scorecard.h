/* Luma: a game's score card (ui/scorecard.c) */
#ifndef SB_SCORECARD_H
#define SB_SCORECARD_H
#include "core/sports.h"
void scorecard_draw(const ScoreCard *c, float x, float y, float w, float h, float focus); /* focus 0..1 */
void scorecard_more(float x, float y, float w, float h, int n, float focus);            /* the row's last card: See all */
#endif
