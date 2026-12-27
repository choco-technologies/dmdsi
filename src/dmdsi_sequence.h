#ifndef DMDSI_SEQUENCE_H
#define DMDSI_SEQUENCE_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#define DMDSI_MAX_PARAMS    32

/* One step of the initialization of a panel: a DCS command, or a pause */
typedef struct
{
    uint32_t    pause_ms;                   /* not 0: a pause, no command */
    uint8_t     command;
    uint8_t     params[DMDSI_MAX_PARAMS];
    size_t      count;
} dmdsi_step_t;

/* (no strtoul: a module has no C library) */
static inline int dmdsi_digit(char c, uint32_t base)
{
    int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    return v < (int)base ? v : -1;
}

/* A number of at least one digit, not above `max`; *at past it */
static inline int dmdsi_number(const char **at, uint32_t base, uint32_t max, uint32_t *value)
{
    uint32_t v = 0;
    const char *p = *at;
    for (int d = dmdsi_digit(*p, base); d >= 0; d = dmdsi_digit(*++p, base))
    {
        v = v * base + (uint32_t)d;
        if (v > max)
            return -EINVAL;
    }
    if (p == *at)
        return -EINVAL;
    *value = v;
    *at = p;
    return 0;
}

static inline int dmdsi_hex_byte(const char **at, uint8_t *value)
{
    uint32_t v = 0;
    int ret = dmdsi_number(at, 16U, 0xFFU, &v);
    *value = (uint8_t)v;
    return ret;
}

/**
 * The next step of a line "CC[:PP,PP...] ~ms ...": 1 and *at past it, 0 at the end of the line, -EINVAL (*at at the fault).
 */
static inline int dmdsi_next_step(const char **at, dmdsi_step_t *step)
{
    while (**at == ' ')
        (*at)++;
    if (**at == '\0')
        return 0;

    step->pause_ms = 0;
    step->command = 0;
    step->count = 0;
    if (**at == '~')
    {
        uint32_t ms = 0;
        (*at)++;
        if (dmdsi_number(at, 10U, 10000U, &ms) != 0 || ms == 0U)
            return -EINVAL;
        step->pause_ms = ms;
    }
    else
    {
        if (dmdsi_hex_byte(at, &step->command) != 0)
            return -EINVAL;
        while (**at == ':' || **at == ',')
        {
            if (step->count >= DMDSI_MAX_PARAMS)
                return -EINVAL;
            (*at)++;
            if (dmdsi_hex_byte(at, &step->params[step->count]) != 0)
                return -EINVAL;
            step->count++;
        }
    }
    return **at == ' ' || **at == '\0' ? 1 : -EINVAL;
}

#endif /* DMDSI_SEQUENCE_H */
