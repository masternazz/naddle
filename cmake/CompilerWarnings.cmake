function(naddle_set_warnings target)
  if(MSVC)
    target_compile_options(
      ${target}
      PRIVATE
        /W4
        /permissive-
        /Zc:__cplusplus
        /utf-8
    )

    if(NADDLE_WARNINGS_AS_ERRORS)
      target_compile_options(${target} PRIVATE /WX)
    endif()
  else()
    target_compile_options(
      ${target}
      PRIVATE
        -Wall
        -Wextra
        -Wpedantic
    )

    if(NADDLE_WARNINGS_AS_ERRORS)
      target_compile_options(${target} PRIVATE -Werror)
    endif()
  endif()
endfunction()
