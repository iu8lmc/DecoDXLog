#pragma once

#include <QtGlobal>

namespace decolog::core {

// Inherited by child processes. Keep this separate from the operator's saved
// alert preferences and from whether a visual notification should be raised.
inline bool testAudioSilent()
{
    return qEnvironmentVariableIntValue("DECODXLOG_TEST_SILENT") == 1;
}

} // namespace decolog::core
