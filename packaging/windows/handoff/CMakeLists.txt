find_program(MIDL midl REQUIRED)
set(idl_dir "${PROJECT_SOURCE_DIR}/third_party/terminal-handoff")
file(MAKE_DIRECTORY "${handoff_generated}")
foreach(interface IConsoleHandoff ITerminalHandoff)
  set(header "${handoff_generated}/${interface}.h")
  set(iid "${handoff_generated}/${interface}_i.c")
  set(proxy "${handoff_generated}/${interface}_p.c")
  add_custom_command(OUTPUT "${header}" "${iid}" "${proxy}"
    BYPRODUCTS "${handoff_generated}/${interface}_dlldata.c"
    COMMAND "${MIDL}" /nologo /env x64 /target NT100 /W1 /char signed
            /h "${interface}.h" /iid "${interface}_i.c" /proxy "${interface}_p.c"
            /dlldata "${interface}_dlldata.c" "${idl_dir}/${interface}.idl"
    WORKING_DIRECTORY "${handoff_generated}" DEPENDS "${idl_dir}/${interface}.idl" VERBATIM)
  list(APPEND proxy_sources "${iid}" "${proxy}")
endforeach()

add_library(SciTermiHandoffProxy SHARED dlldata.c SciTermiHandoffProxy.def ${proxy_sources})
target_include_directories(SciTermiHandoffProxy PRIVATE "${handoff_generated}")
target_compile_definitions(SciTermiHandoffProxy PRIVATE WIN32 _WIN32_WINNT=0x0A00 REGISTER_PROXY_DLL
  "PROXY_CLSID_IS={0x6ADC3D17,0x54D3,0x41B9,{0xA7,0x93,0x03,0x82,0x6E,0x1F,0x92,0x1B}}")
target_link_libraries(SciTermiHandoffProxy PRIVATE rpcrt4 oleaut32 uuid)
set_target_properties(SciTermiHandoffProxy PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
