#ifndef HostApiH
#define HostApiH

#include <string>

namespace Json
{
    class Value;
}

/** \brief Call tSIP host method (plugin interface v2)
    \param method method name, e.g. "Call", "Answer"
    \param params JSON object with parameters
    \param result receives parsed result (may be NULL)
    \return TSIP_OK (0) or TSIP_ERR_* code
*/
int HostInvoke(const char *method, const Json::Value &params, Json::Value *result);

#endif
