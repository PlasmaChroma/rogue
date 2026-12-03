#ifndef ROGUE_FOOD_H
#define ROGUE_FOOD_H

#define HUNGERTIME 1300
#define MORETIME 150
#define STOMACHSIZE 2000
#define STARVATION_LIMIT (-851) /* fatal at the start of a digestion turn */
#define MEAL_MIN (HUNGERTIME - 200)
#define MEAL_OUTCOMES 400
#define SAFE_MEAL_LEVEL (STOMACHSIZE - (MEAL_MIN + MEAL_OUTCOMES - 1))

#endif
