// Version.h : the one place the OBS-Talk version number is defined.
//
// Used by the C++ code, the VERSIONINFO resource in OBS-Talk.rc and the GitHub release workflow
// (.github/workflows/release.yml), which refuses to publish a tag that does not match
// OBSTALK_VERSION_STRING. To release an update: bump all four values below, commit, then push a
// tag named "v" + OBSTALK_VERSION_STRING (for example v1.0.7). See RELEASING.md.
//
// Keep this file plain #defines so the resource compiler can read it.

#pragma once

#define OBSTALK_VERSION_MAJOR 1
#define OBSTALK_VERSION_MINOR 0
#define OBSTALK_VERSION_PATCH 10
#define OBSTALK_VERSION_STRING "1.0.10"

// GitHub repository that publishes OBS-Talk releases; the updater checks its latest release.
#define OBSTALK_GITHUB_OWNER "clharrysmith611"
#define OBSTALK_GITHUB_REPO  "OBS-Talk"
