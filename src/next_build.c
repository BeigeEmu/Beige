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

/* What the title bar shows after the name: the version only for a release,
   "0.1 - Release 1"; a development build shows its commit instead,
   "045b1fd3a build 88" (or the version, when git was not to be had). */
const char *
next_version(void)
{
    static char text[64];

    if (next_release[0])
        snprintf(text, sizeof(text), "%s - Release %s", EMU_VERSION_FULL, next_release);
    else
        snprintf(text, sizeof(text), "%s build %d", NEXT_COMMIT[0] ? NEXT_COMMIT : EMU_VERSION_FULL,
                 next_build_number);
    return text;
}
