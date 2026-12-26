# CEF-only adapters. Compile in the consuming host so its CEF version,
# test fixtures and sandbox configuration do not leak to other targets.
function(starryfish_cef_features target)
  set(shared "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
  target_sources(${target} PRIVATE "${shared}/login_client.cpp" "${shared}/game_ui.cpp"
                 "${shared}/game_keys.cpp" "${shared}/cooldown_observer.cpp"
                 "${shared}/model_view.cpp" "${shared}/../posix/model_socket.cpp"
                 "${shared}/cache_cef.cpp")
  target_include_directories(${target} PRIVATE "${shared}" "${shared}/../posix")
endfunction()
