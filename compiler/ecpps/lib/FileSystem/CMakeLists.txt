ecppsComponent(FileSystem
    IncludeDirectory.cpp
    SourceScanner.cpp
)
ecppsHeaders(ecppsFileSystem FileSystem Shared Machine Diagnostics)
target_link_libraries(ecppsFileSystem PUBLIC ECPPS::Shared ECPPS::Diagnostics)
