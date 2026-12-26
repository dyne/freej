# Materialize the guide from doc even when Git checks out its symlink as text.
install(DIRECTORY "${PROJECT_SOURCE_DIR}/.agents/skills/freej/"
    DESTINATION "${freej_skill}"
    FILES_MATCHING PATTERN "*.md" PATTERN "*.py" PATTERN "*.js"
    PATTERN "*.json" PATTERN "*.yaml"
    PATTERN "clicks.wav" PATTERN "colors.mkv"
    PATTERN "__pycache__" EXCLUDE PATTERN "guide" EXCLUDE)
foreach(page IN ITEMS editor editing-guide scripting-picture scripting-recipes
                      blender-export blender-javascript gpu-benchmarks windows)
    install(FILES "${PROJECT_SOURCE_DIR}/doc/${page}.md" DESTINATION "${freej_skill}/guide")
endforeach()
install(DIRECTORY "${PROJECT_SOURCE_DIR}/doc/editor-demo/keynote"
    DESTINATION "${freej_skill}/guide/editor-demo" FILES_MATCHING PATTERN "*.json")
