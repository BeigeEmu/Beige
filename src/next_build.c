/*
 * Beige  A fork of 86Box with extra features.
 *
 *             The build number, which goes up with every successful build,
 *             the commit it was built from, and the release, when the build
 *             is one (NEXT_RELEASE in the environment of the build;
 *             cmake/NextBuildNumber.cmake).  Kept in this one file so a new
 *             number recompiles nothing else.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#include <stdio.h>
#include <beige/version.h>
#include <beige/next_build.h>

const int  next_build_number = NEXT_BUILD_NUMBER;
const char next_release[]    = NEXT_RELEASE;

/* What the title bar shows after the name: "v0.1" for a release; for a
   development build the last version released before its commit and the
   commit, "pos-v0.1 rev.dc49b10c8" (just "pos-v0.1" when git was not to be
   had). */
const char *
next_version(void)
{
    static char text[96];

    if (next_release[0])
        snprintf(text, sizeof(text), "v%s", EMU_VERSION);
    else if (NEXT_COMMIT[0])
        snprintf(text, sizeof(text), "pos-v%s rev.%s", NEXT_LAST_RELEASE, NEXT_COMMIT);
    else
        snprintf(text, sizeof(text), "pos-v%s", NEXT_LAST_RELEASE);
    return text;
}
