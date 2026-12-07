#pragma once
#include <stdbool.h>

#define ENC_PPR             2048  // match the AMT103 dip switches
#define ENC_STEPS_PER_REV   48
#define ENC_REVERSE         0

void encoder_init(void);

// steps since last call, + = cw
int encoder_take_steps(void);
