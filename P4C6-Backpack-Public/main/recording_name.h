/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
/* FAT names are case-insensitive. Recognize recNNNN.<extension> so legacy
 * .h264/.ts files also reserve their index when new recordings use .mkv. */
int recording_index_from_name(const char *name);
