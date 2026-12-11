# Run as `cmake -DSRC=<source dir> -P CheckTranslatable.cmake` (the test
# tst_translatable). Fails on a QCoreApplication::translate call whose
# context or text is not a literal: lupdate cannot see its text, marks the
# translation it had as vanished, and lrelease leaves it out, so the text
# shows in English in the Turkish window. Use tr() in a class, or a class
# with Q_DECLARE_TR_FUNCTIONS(<context>) and Class::tr("text"). A line whose
# texts lupdate finds another way says so in a "// lupdate:" comment on the
# line before.
file(GLOB_RECURSE files "${SRC}/src/*.cpp" "${SRC}/src/*.h")
set(bad "")
foreach(f IN LISTS files)
  # Read whole and split at newlines (file(STRINGS) would split at ";" and
  # at bytes outside ASCII).
  file(READ "${f}" text)
  string(REPLACE ";" "<semicolon>" text "${text}")
  string(REPLACE "\n" ";" lines "${text}")
  set(prev "")
  set(n 0)
  foreach(line IN LISTS lines)
    math(EXPR n "${n} + 1")
    if(line MATCHES "QCoreApplication::translate\\([ \t]*([A-Za-z_]|\"[^\"]*\",[ \t]*[A-Za-z_])"
       AND NOT line MATCHES "QT_TRANSLATE_N?_?NOOP"
       AND NOT prev MATCHES "// lupdate:")
      file(RELATIVE_PATH rel "${SRC}" "${f}")
      string(APPEND bad "  ${rel}:${n}: ${line}\n")
    endif()
    set(prev "${line}")
  endforeach()
endforeach()
if(bad)
  message(FATAL_ERROR "Texts lupdate cannot see (see cmake/CheckTranslatable.cmake):\n${bad}")
endif()
