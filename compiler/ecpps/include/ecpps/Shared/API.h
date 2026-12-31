#pragma once

#if !defined(ECPPS_SHARED_LIBS)
#define ECPPS_API(component)
#elif defined(_WIN32)
#define ECPPS_DETAIL_OWNER_1 ,
#define ECPPS_DETAIL_OWNER(value) ECPPS_DETAIL_OWNER_##value
#define ECPPS_DETAIL_SELECT_API(first, second, third, ...) third
#define ECPPS_DETAIL_EXPAND_API(owner) \
     ECPPS_DETAIL_SELECT_API(owner, __declspec(dllexport), __declspec(dllimport))
#define ECPPS_API(component) ECPPS_DETAIL_EXPAND_API(ECPPS_DETAIL_OWNER(ECPPS_BUILDING_##component))
#elif defined(__GNUC__) || defined(__clang__)
#define ECPPS_API(component) __attribute__((visibility("default")))
#else
#define ECPPS_API(component)
#endif
