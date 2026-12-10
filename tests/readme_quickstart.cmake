# Fails unless the README's quickstart block, the first ```cpp fence after the
# marker comment, is byte-for-byte equal to examples/quickstart.cpp.
# Usage: cmake -DREADME=<README.md> -DEXAMPLE=<quickstart.cpp> -P readme_quickstart.cmake

file(READ "${README}" readme)
file(READ "${EXAMPLE}" example)

if(NOT readme MATCHES "<!-- examples/quickstart\\.cpp -->\r?\n```cpp\n")
  message(
    FATAL_ERROR
    "README.md has no ```cpp block after '<!-- examples/quickstart.cpp -->'"
  )
endif()
string(
  REGEX REPLACE
  "^.*<!-- examples/quickstart\\.cpp -->\r?\n```cpp\n"
  ""
  block
  "${readme}"
)
if(NOT block MATCHES "\n```(\r?\n|$)")
  message(FATAL_ERROR "README.md's quickstart block is not closed")
endif()
string(REGEX REPLACE "\n```(\r?\n.*|$)" "\n" block "${block}")

if(NOT block STREQUAL example)
  message(
    FATAL_ERROR
    "README.md's quickstart block differs from ${EXAMPLE}. Copy the file into the block."
  )
endif()
