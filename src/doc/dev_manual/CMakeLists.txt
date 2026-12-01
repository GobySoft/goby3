file(GLOB MD_SRC ../markdown/*.md)

file(GLOB FIGURES RELATIVE ${goby_SRC_DIR}/doc/markdown/images ${goby_SRC_DIR}/doc/markdown/images/*)
foreach(F ${FIGURES})
  configure_file(${goby_SRC_DIR}/doc/markdown/images/${F} ${CMAKE_BINARY_DIR}/share/goby/doc/html/images/${F} COPYONLY)
endforeach()


set(DOC_DEPENDS_LIBS "${DOC_DEPENDS_LIBS};goby")

if(build_moos)
  set(DOC_DEPENDS_LIBS "${DOC_DEPENDS_LIBS};goby_moos")
endif()

if(build_zeromq)
  set(DOC_DEPENDS_LIBS "${DOC_DEPENDS_LIBS};goby_zeromq")
endif()

add_custom_command(OUTPUT ${goby_SHARE_DIR}/goby/doc/goby-dev.pdf
  COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/doxy2pdf.sh
  ARGS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR} ${goby_SHARE_DIR}/goby/doc/goby-dev.pdf
  DEPENDS ${DOC_DEPENDS_LIBS} ${MD_SRC}
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src/doc/markdown
)

add_custom_command(OUTPUT ${goby_SHARE_DIR}/goby/doc/html/index.html
  COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/doxy2html.sh
  ARGS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}
  DEPENDS ${DOC_DEPENDS_LIBS} goby-dev.doxy.in ${MD_SRC}
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src/doc/markdown
)

set(doc_mathjax_relpath "" CACHE STRING "Location of MathJax for the HTML documentation, e.g. /usr/share/javascript/mathjax (empty: Doxygen's default CDN)")
if(doc_mathjax_relpath)
  set(DOXYGEN_MATHJAX_RELPATH "MATHJAX_RELPATH = ${doc_mathjax_relpath}")
endif()

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/goby-dev.doxy.in ${CMAKE_CURRENT_BINARY_DIR}/goby-dev.doxy @ONLY)

option(build_doc_pdf "Build PDF Developers Documentation" OFF)

if(build_doc_pdf)
  add_custom_target(dev-pdf ALL DEPENDS ${goby_SHARE_DIR}/goby/doc/goby-dev.pdf)
endif()

option(build_doc_html "Build HTML Developers Documentation" ON)

if(build_doc_html)
  add_custom_target(dev-html ALL DEPENDS ${goby_SHARE_DIR}/goby/doc/html/index.html)
endif()

set_directory_properties(PROPERTIES ADDITIONAL_MAKE_CLEAN_FILES ${goby_SHARE_DIR}/goby/doc/html)
