# Convert a compiled SPIR-V binary into a small C++ header.
file(READ "${INPUT}" HEX_DUMP HEX)
string(REGEX REPLACE "(..)" "0x\\1, " HEX_DUMP "${HEX_DUMP}")
string(STRIP "${HEX_DUMP}" HEX_DUMP)

file(WRITE "${OUTPUT}"
  "#pragma once\n"
  "#include <cstddef>\n"
  "#include <cstdint>\n"
  "inline constexpr uint8_t ${SYMBOL}[] = { ${HEX_DUMP} };\n"
  "inline constexpr size_t ${SYMBOL}_size = sizeof(${SYMBOL});\n"
)
