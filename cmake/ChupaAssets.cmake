include_guard(GLOBAL)

# chupa_embed_assets(TARGET <target> [DIR <assets_dir>] [NAMESPACE <ns>]
#                    [CPP <prebuilt.cpp> HPP <prebuilt.hpp>])
#
# Runs chupa_packer at build time, embeds every regular file under <assets_dir>
# into <target>, and adds a target-private include directory containing the
# generated "chupa_assets.hpp" header. The header declares:
#
#   <ns>::chupa::AssetBundle make_assets();
#
# The default namespace is "chupa_assets".
#
# Cross-compiling: pass -DCHUPA_PACKER_EXECUTABLE=<host chupa_packer> or pass
# pre-generated CPP/HPP files. The packer is a host tool and cannot be built by
# the NDK toolchain itself.
function(chupa_embed_assets)
  cmake_parse_arguments(ARG "" "TARGET;DIR;NAMESPACE;CPP;HPP" "" ${ARGN})

  if(NOT ARG_TARGET)
    message(FATAL_ERROR "chupa_embed_assets: TARGET is required")
  endif()
  if(NOT TARGET "${ARG_TARGET}")
    message(FATAL_ERROR "chupa_embed_assets: target '${ARG_TARGET}' does not exist")
  endif()

  if(NOT ARG_NAMESPACE)
    set(ARG_NAMESPACE "chupa_assets")
  endif()

  if(NOT ARG_CPP AND CHUPA_ASSETS_CPP)
    set(ARG_CPP "${CHUPA_ASSETS_CPP}")
  endif()
  if(NOT ARG_HPP AND CHUPA_ASSETS_HPP)
    set(ARG_HPP "${CHUPA_ASSETS_HPP}")
  endif()

  if(ARG_CPP OR ARG_HPP)
    if(NOT ARG_CPP OR NOT ARG_HPP)
      message(FATAL_ERROR
        "chupa_embed_assets: CPP and HPP must be provided together")
    endif()
    get_filename_component(prebuilt_cpp "${ARG_CPP}" ABSOLUTE
      BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    get_filename_component(prebuilt_hpp "${ARG_HPP}" ABSOLUTE
      BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT EXISTS "${prebuilt_cpp}" OR NOT EXISTS "${prebuilt_hpp}")
      message(FATAL_ERROR
        "chupa_embed_assets: pre-generated assets are missing: "
        "${prebuilt_cpp} / ${prebuilt_hpp}")
    endif()
    get_filename_component(prebuilt_dir "${prebuilt_hpp}" DIRECTORY)
    set_source_files_properties("${prebuilt_cpp}" "${prebuilt_hpp}"
      PROPERTIES GENERATED TRUE)
    set_source_files_properties("${prebuilt_hpp}" PROPERTIES HEADER_FILE_ONLY TRUE)
    target_sources("${ARG_TARGET}" PRIVATE "${prebuilt_cpp}" "${prebuilt_hpp}")
    target_include_directories("${ARG_TARGET}" PRIVATE "${prebuilt_dir}")
    return()
  endif()

  if(NOT ARG_DIR)
    message(FATAL_ERROR "chupa_embed_assets: DIR or CPP/HPP is required")
  endif()

  if(NOT TARGET chupa_packer AND CHUPA_PACKER_EXECUTABLE)
    if(NOT EXISTS "${CHUPA_PACKER_EXECUTABLE}")
      message(FATAL_ERROR
        "chupa_embed_assets: CHUPA_PACKER_EXECUTABLE does not exist: "
        "${CHUPA_PACKER_EXECUTABLE}")
    endif()
    add_executable(chupa_packer IMPORTED GLOBAL)
    set_target_properties(chupa_packer PROPERTIES
      IMPORTED_LOCATION "${CHUPA_PACKER_EXECUTABLE}")
  endif()

  if(NOT TARGET chupa_packer)
    if(CMAKE_CROSSCOMPILING)
      message(FATAL_ERROR
        "chupa_embed_assets: chupa_packer is a host tool and is not built "
        "while cross-compiling. Pass -DCHUPA_PACKER_EXECUTABLE=<host packer> "
        "or -DCHUPA_ASSETS_CPP=<file> -DCHUPA_ASSETS_HPP=<file>.")
    endif()
    message(FATAL_ERROR "chupa_embed_assets: the chupa_packer target is missing")
  endif()

  get_filename_component(assets_dir "${ARG_DIR}" ABSOLUTE
    BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  if(NOT IS_DIRECTORY "${assets_dir}")
    message(FATAL_ERROR "chupa_embed_assets: '${assets_dir}' is not a directory")
  endif()

  set(output_dir "${CMAKE_CURRENT_BINARY_DIR}/chupa_assets/${ARG_TARGET}")
  set(output_cpp "${output_dir}/chupa_assets.cpp")
  set(output_hpp "${output_dir}/chupa_assets.hpp")

  file(GLOB_RECURSE asset_files CONFIGURE_DEPENDS "${assets_dir}/*")

  get_target_property(packer_imported chupa_packer IMPORTED)
  if(packer_imported)
    set(packer_dependency "")
  else()
    set(packer_dependency chupa_packer)
  endif()

  add_custom_command(
    OUTPUT "${output_cpp}" "${output_hpp}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${output_dir}"
    COMMAND $<TARGET_FILE:chupa_packer>
            --input "${assets_dir}"
            --output-cpp "${output_cpp}"
            --output-hpp "${output_hpp}"
            --namespace "${ARG_NAMESPACE}"
    DEPENDS ${packer_dependency} ${asset_files}
    COMMENT "Embedding Chupa assets from ${assets_dir}"
    VERBATIM)

  set_source_files_properties("${output_cpp}" "${output_hpp}" PROPERTIES GENERATED TRUE)
  set_source_files_properties("${output_hpp}" PROPERTIES HEADER_FILE_ONLY TRUE)
  target_sources("${ARG_TARGET}" PRIVATE "${output_cpp}" "${output_hpp}")
  target_include_directories("${ARG_TARGET}" PRIVATE "${output_dir}")
  if(packer_dependency)
    add_dependencies("${ARG_TARGET}" chupa_packer)
  endif()
endfunction()
