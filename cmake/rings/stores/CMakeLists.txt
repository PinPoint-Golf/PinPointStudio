# pp_stores — the stores and file doors of src/Stores (the Adapters ring's one library), as one static library (#424):
# the session, athlete, Rig, studio-profile and rule-data stores, the swing document's reader and writer, the phase
# grid and series stores, the session archiver. Defined once for both trees by pp_require_ring(stores)
# (cmake/PinPointRings.cmake). It links pp_domain (and through it the inner rings), pinpoint_swingstore (the one door
# to swing.ppsw, which stays its own library, compiled optimised: cmake/swingstore) and Qt.
#
# Not here, and why (each stays in the lists of the targets that compile it today; library_membership_lint_test does
# not count them, since no ring library holds them):
#  - swing_store.cpp, ppsw_qt.cpp: pinpoint_swingstore's;
#  - the files that need OpenCV or the Buffer: recording_loader.cpp (and the MP4 reader it builds,
#    Analysis/mp4_frame_reader.cpp), recording_phase_grid.cpp (it calls the loader), swing_video_writer.cpp, sensor_stream_writer.cpp and
#    capture_writers.cpp (the Buffer's window) and
#    export_tone.cpp (cv::Mat). In here they would make every user of the stores link OpenCV for five files;
#  - the encoders and the zip exporter (video_encoder.cpp, ffmpeg_video_encoder.cpp, swing_zip_exporter.cpp): FFmpeg,
#    OpenCV and Qt Concurrent, which the test tree does not build; so this library needs no AUTOMOC;
#  - swing_folder_reanalysis.cpp: the offline tools' only, and it calls the re-analysis pipeline (Analysis).
# Two of its files call ppSettings() (athlete_store.cpp, rule_data_store.cpp): store_isolation_lint_test follows a
# test's link into this library to find them.

if(NOT TARGET pinpoint_swingstore)
    message(FATAL_ERROR "pp_stores links pinpoint_swingstore: define it before pp_require_ring(stores)")
endif()
pp_require_ring(domain)

set(_st ${PP_RINGS_SRC}/Stores)
add_library(pp_stores STATIC
    ${_st}/athlete_store.cpp
    ${_st}/ball_track_writer.cpp
    ${_st}/firing_reader_store.cpp
    ${_st}/library_conversion_store.cpp   # the library's conversion to swing.ppsw (phase 5, Q1; goes with step 3.0)
    ${_st}/library_files_store.cpp   # the library's own files (shot-ownership plan phase 5, Q3)
    ${_st}/phase_grid_store.cpp
    ${_st}/recording_header.cpp
    ${_st}/rig_store.cpp
    ${_st}/rule_data_reads.cpp
    ${_st}/rule_data_store.cpp
    ${_st}/series_store.cpp
    ${_st}/session_archiver.cpp
    ${_st}/session_index_summary.cpp
    ${_st}/session_store.cpp
    ${_st}/studio_profile_store.cpp
    # The analysis block and its one projection, pure JSON, in the Analysis folder (#379 step 15): built here, as before.
    ${PP_RINGS_SRC}/Analysis/swing_analysis_detail.cpp
    ${_st}/swing_doc_reader.cpp
    ${_st}/swing_doc_writer.cpp
    ${_st}/swing_paths.cpp
    ${_st}/swing_store_repository.cpp
    ${_st}/tool_files.cpp     # a tool's own files and the --out guard (shot-ownership plan phase 3)
)
target_link_libraries(pp_stores PUBLIC pp_domain pinpoint_swingstore)

pp_ring_settings(pp_stores)

# THE MIGRATION WRITE KEY (src/DomainModel/migration_write_keys.h; the shot-ownership plan's phase 3b): the library's
# conversion is one of the four migration files, so it alone of this ring is compiled with the key's define. Per source
# file, never on the ring. Step 3.0 deletes it with the file.
set_source_files_properties(${_st}/library_conversion_store.cpp PROPERTIES COMPILE_DEFINITIONS PP_MIGRATION_WRITE_KEYS)
