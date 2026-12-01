# Compile the same source bytes used by gbrowser_core; no platform stubs.
add_library(starryfish_policy STATIC
  ../src/capture_session.cpp
  ../src/gbf_policy.cpp
  ../src/static_cache_policy.cpp
  ../src/proxy_initialization.cpp
  ../src/proxy_preference_model.cpp
  ../src/component_update.cpp
  ../src/tarou_pane.cpp)
target_include_directories(starryfish_policy PUBLIC ../src)
target_compile_features(starryfish_policy PUBLIC cxx_std_17)
set_target_properties(starryfish_policy PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
