# In this two-node topology the first sleepy-child update can be queued
# immediately after leader startup. The normal time tick starts at a random
# 0..1000 ms and missing one poll costs another idle interval (~7.5 s).
# Compile only this application's copy, leaving the shared SDK unchanged.
idf_component_get_property(ot_lib openthread COMPONENT_LIB)
idf_component_get_property(ot_component openthread COMPONENT_DIR)
set(thread_dir "${ot_component}/openthread/src/core/thread")
set(original "${thread_dir}/mle_ftd.cpp")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/mle_ftd.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}")
file(READ "${original}" code)
set(anchor [=[            // Remove children that do not have a matching RLOC16
            RemoveNeighbor(child);
        }]=])
set(early [=[        else if (aRole == kRoleLeader && child.IsStateRestored() && !child.IsRxOnWhenIdle())
        {
            mDelayedSender.ScheduleChildUpdateRequestToChild(child, kChildUpdateRestoreGapInterval);
        }]=])
string(REPLACE "${anchor}" "${anchor}\n${early}" updated "${code}")
if(updated STREQUAL code)
    message(FATAL_ERROR "Unexpected OpenThread child restoration code. Check the pinned ESP-IDF revision.")
endif()
string(REPLACE [=[#include "mle.hpp"]=] [=[#include "thread/mle.hpp"]=] updated "${updated}")
file(CONFIGURE OUTPUT "${generated}" CONTENT "@updated@" @ONLY)
set_source_files_properties("${original}" TARGET_DIRECTORY ${ot_lib} PROPERTIES HEADER_FILE_ONLY TRUE)
target_sources(${ot_lib} PRIVATE "${generated}")
