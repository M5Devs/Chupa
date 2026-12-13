include_guard(GLOBAL)

# chupa_embed_assets(TARGET <target> DIR <assets_dir> [NAMESPACE <ns>])
#
# Runs chupa_packer at build time, embeds every regular file under <assets_dir>
# into <target>, and adds a target-private include directory containing the
# generated "chupa_assets.hpp" header. The header declares:
#
#   <ns>::chupa::AssetBundle make_assets();
#
# The default namespace is "chupa_assets".
function(chupa_embed_assets)
  cmake_parse_arguments(ARG "" "TARGET;DIR;NAMESPACE" "" ${ARGN})

  if(NOT ARG_TARGET)
    message(FATAL_ERROR "chupa_embed_assets: TARGET is required")
  endif()
  if(NOT ARG_DIR)
    message(FATAL_ERROR "chupa_embed_assets: DIR is required")
  endif()
  if(NOT TARGET "${ARG_TARGET}")
    message(FATAL_ERROR "chupa_embed_assets: target '${ARG_TARGET}' does not exist")
  endif()
  if(NOT TARGET chupa_packer)
    message(FATAL_ERROR "chupa_embed_assets: the chupa_packer target is missing")
  endif()

  if(NOT ARG_NAMESPACE)
    set(ARG_NAMESPACE "chupa_assets")
  endif()

  get_filename_component(assets_dir "${ARG_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  if(NOT IS_DIRECTORY "${assets_dir}")
    message(FATAL_ERROR "chupa_embed_assets: '${assets_dir}' is not a directory")
  endif()

  set(output_dir "${CMAKE_CURRENT_BINARY_DIR}/chupa_assets/${ARG_TARGET}")
  set(output_cpp "${output_dir}/chupa_assets.cpp")
  set(output_hpp "${output_dir}/chupa_assets.hpp")

  file(GLOB_RECURSE asset_files CONFIGURE_DEPENDS "${assets_dir}/*")

  add_custom_command(
    OUTPUT "${output_cpp}" "${output_hpp}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${output_dir}"
    COMMAND $<TARGET_FILE:chupa_packer>
            --input "${assets_dir}"
            --output-cpp "${output_cpp}"
            --output-hpp "${output_hpp}"
            --namespace "${ARG_NAMESPACE}"
    DEPENDS chupa_packer ${asset_files}
    COMMENT "Embedding Chupa assets from ${assets_dir}"
    VERBATIM)

  set_source_files_properties("${output_cpp}" "${output_hpp}" PROPERTIES GENERATED TRUE)
  set_source_files_properties("${output_hpp}" PROPERTIES HEADER_FILE_ONLY TRUE)
  target_sources("${ARG_TARGET}" PRIVATE "${output_cpp}" "${output_hpp}")
  target_include_directories("${ARG_TARGET}" PRIVATE "${output_dir}")
  add_dependencies("${ARG_TARGET}" chupa_packer)
endfunction()
