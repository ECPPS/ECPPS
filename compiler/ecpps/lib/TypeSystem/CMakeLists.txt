ecppsComponent(TypeSystem
    ArithmeticTypes.cpp
    CompoundTypes.cpp
    Entities.cpp
    TypeBase.cpp
    TypeContext.cpp
)
ecppsHeaders(ecppsTypeSystem TypeSystem Machine Execution Parsing Shared Diagnostics)
target_link_libraries(ecppsTypeSystem PUBLIC ECPPS::Machine ECPPS::Shared ECPPS::Diagnostics)
