# Incremental resource copies leave withdrawn fonts in a redistributable build tree.
file(GLOB staged_fonts LIST_DIRECTORIES false RELATIVE "${destination}" "${destination}/*.ttf")
foreach(font IN LISTS staged_fonts)
  if(NOT EXISTS "${source}/${font}")
    file(REMOVE "${destination}/${font}")
  endif()
endforeach()
