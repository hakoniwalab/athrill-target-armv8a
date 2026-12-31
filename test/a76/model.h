#ifndef A76_MODEL_H
#define A76_MODEL_H

#include <stdint.h>

#define LSE_CASES (168U * 200U)
#define ALL_CASES (LSE_CASES + 4U * 200U)
#define DATA_OFFSET 16U

typedef struct {
	uint64_t x[31];
	uint64_t sp;
	uint64_t nzcv;
	uint64_t saved_sp;
	uint8_t data[48];
} State;

uint32_t case_word(uint32_t index);
void case_input(State *state, uint32_t index, uint64_t address);
void model(State *state, uint32_t word);

#endif
