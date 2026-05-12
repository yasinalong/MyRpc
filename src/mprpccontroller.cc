#include "mprpccontroller.h"

void MprpcController::Reset()
{
    m_failed = false;
    m_errText.clear();
}
void MprpcController::SetFailed(const std::string &reason)
{
    m_failed = true;
    m_errText = reason;
}
bool MprpcController::Failed() const
{
    return m_failed;
}
std::string MprpcController::ErrorText() const
{
    return m_errText;
}