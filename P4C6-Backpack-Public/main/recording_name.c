/* SPDX-License-Identifier: Apache-2.0 */
#include "recording_name.h"

int recording_index_from_name(const char *name)
{
    if (!name) return -1;
    const char prefix[] = "rec";
    for (int i = 0; i < 3; i++) {
        char c = *name++;
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c != prefix[i]) return -1;
    }
    int index = 0;
    for (int i = 0; i < 4; i++) {
        char c = *name++;
        if (c < '0' || c > '9') return -1;
        index = index * 10 + c - '0';
    }
    if (*name++ != '.' || !*name) return -1;
    return index;
}
