cmake_minimum_required(VERSION 3.21)
project(WorldLoomConstruction LANGUAGES CXX)
find_package(WorldLoom CONFIG REQUIRED)
worldloom_native_extension(
    MANIFEST extension.json
    COMMON models/dynamics.cpp models/bundle.cpp models/catalog.cpp models/environment.cpp models/rules.cpp
    RUNTIME play/export.cpp play/protocol.cpp play/bindings.cpp play/navigation.cpp play/agent.cpp
    STUDIO studio/export.cpp studio/authoring.cpp studio/authoring_building.cpp studio/authoring_spatial.cpp studio/operations.cpp
    CLIENT client EDITOR editor)
