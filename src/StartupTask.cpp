#include "StartupTask.h"
#include "InstallState.h"
#include "RestartProcess.h"
#include "UniqueHandles.h"

#include <objbase.h>
#include <sddl.h>
#include <shellapi.h>
#include <taskschd.h>
#include <wrl/client.h>

#include <memory>
#include <optional>
#include <vector>

namespace alttabc
{
namespace
{
using Microsoft::WRL::ComPtr;
constexpr std::wstring_view kTaskArgument = L"--startup-task";
constexpr std::wstring_view kRequesterSidArgument = L"--requester-sid";
constexpr std::wstring_view kInstallArgument = L"install";
constexpr std::wstring_view kQueryArgument = L"query";
constexpr std::wstring_view kRemoveArgument = L"remove";
constexpr std::wstring_view kRemoveAllArgument = L"remove-all";
constexpr std::wstring_view kTaskPrefix = L"AltTabC-Startup-";
constexpr HRESULT kTaskNotFound = static_cast<HRESULT>(0x8004130Fu);

class LocalArgumentList
{
public:
    explicit LocalArgumentList(wchar_t** value) noexcept : value_(value) {}
    ~LocalArgumentList() { if (value_) LocalFree(value_); }
    LocalArgumentList(const LocalArgumentList&) = delete;
    LocalArgumentList& operator=(const LocalArgumentList&) = delete;
private:
    wchar_t** value_{};
};

class Bstr
{
public:
    explicit Bstr(std::wstring_view value)
        : value_(SysAllocStringLen(value.data(), static_cast<UINT>(value.size()))) {}
    ~Bstr() { SysFreeString(value_); }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    [[nodiscard]] BSTR get() const noexcept { return value_; }
    [[nodiscard]] explicit operator bool() const noexcept { return value_ != nullptr; }
private:
    BSTR value_{};
};

class ComApartment
{
public:
    ComApartment() noexcept : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComApartment() { if (SUCCEEDED(result_)) CoUninitialize(); }
    [[nodiscard]] bool Ready() const noexcept
    {
        return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
    }
private:
    HRESULT result_{};
};

std::optional<std::wstring> CurrentUserSid()
{
    HANDLE rawToken{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &rawToken)) return std::nullopt;
    const UniqueHandle token(rawToken);
    DWORD size{};
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !size) return std::nullopt;
    std::vector<std::byte> buffer(size);
    if (!GetTokenInformation(token.get(), TokenUser, buffer.data(), size, &size))
        return std::nullopt;
    wchar_t* text{};
    if (!ConvertSidToStringSidW(
            reinterpret_cast<const TOKEN_USER*>(buffer.data())->User.Sid, &text))
        return std::nullopt;
    const std::wstring result(text);
    LocalFree(text);
    return result;
}

bool IsValidSidText(std::wstring_view value) noexcept
{
    if (value.empty() || value.size() > 184 ||
        value.find_first_of(L" \t\r\n\"") != std::wstring_view::npos) return false;
    PSID sid{};
    const std::wstring owned(value);
    if (!ConvertStringSidToSidW(owned.c_str(), &sid)) return false;
    LocalFree(sid);
    return true;
}

bool ConnectTaskService(ComPtr<ITaskService>& service, ComPtr<ITaskFolder>& root)
{
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&service)))) return false;
    VARIANT empty;
    VariantInit(&empty);
    if (FAILED(service->Connect(empty, empty, empty, empty))) return false;
    const Bstr rootPath(L"\\");
    return rootPath && SUCCEEDED(service->GetFolder(rootPath.get(), &root));
}

std::wstring ParentDirectory(std::wstring_view path)
{
    const auto separator = path.find_last_of(L"\\/");
    return separator == std::wstring_view::npos ? std::wstring{} :
                                                  std::wstring(path.substr(0, separator));
}

HRESULT DeleteTask(ITaskFolder& root, std::wstring_view taskName)
{
    const Bstr name(taskName);
    if (!name) return E_OUTOFMEMORY;
    const HRESULT result = root.DeleteTask(name.get(), 0);
    return result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || result == kTaskNotFound
        ? S_OK : result;
}

HRESULT DeleteAllTasks(ITaskFolder& root)
{
    ComPtr<IRegisteredTaskCollection> tasks;
    if (FAILED(root.GetTasks(TASK_ENUM_HIDDEN, &tasks))) return E_FAIL;
    LONG count{};
    if (FAILED(tasks->get_Count(&count))) return E_FAIL;
    std::vector<std::wstring> names;
    for (LONG index = 1; index <= count; ++index) {
        VARIANT itemIndex;
        VariantInit(&itemIndex); itemIndex.vt = VT_I4; itemIndex.lVal = index;
        ComPtr<IRegisteredTask> task;
        BSTR rawName{};
        if (FAILED(tasks->get_Item(itemIndex, &task)) || FAILED(task->get_Name(&rawName)))
            return E_FAIL;
        const std::wstring name(rawName ? rawName : L"");
        SysFreeString(rawName);
        if (name.starts_with(kTaskPrefix)) names.push_back(name);
    }
    for (const auto& name : names)
        if (FAILED(DeleteTask(root, name))) return E_FAIL;
    return S_OK;
}

HRESULT RegisterTask(ITaskService& service, ITaskFolder& root,
                     std::wstring_view taskName, std::wstring_view userSid)
{
    const auto executablePath = InstalledExecutablePath();
    if (!executablePath || !IsInstalledBuild()) return E_ACCESSDENIED;
    ComPtr<ITaskDefinition> definition;
    if (FAILED(service.NewTask(0, &definition))) return E_FAIL;
    ComPtr<IRegistrationInfo> registration;
    const Bstr author(L"AltTabC");
    const Bstr description(L"AltTabCをサインイン時に管理者として起動します。");
    if (!author || !description || FAILED(definition->get_RegistrationInfo(&registration)) ||
        FAILED(registration->put_Author(author.get())) ||
        FAILED(registration->put_Description(description.get()))) return E_FAIL;
    const Bstr sid(userSid);
    ComPtr<IPrincipal> principal;
    if (!sid || FAILED(definition->get_Principal(&principal)) ||
        FAILED(principal->put_UserId(sid.get())) ||
        FAILED(principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN)) ||
        FAILED(principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST))) return E_FAIL;
    ComPtr<ITaskSettings> settings;
    const Bstr noLimit(L"PT0S");
    if (!noLimit || FAILED(definition->get_Settings(&settings)) ||
        FAILED(settings->put_Enabled(VARIANT_TRUE)) ||
        FAILED(settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE)) ||
        FAILED(settings->put_StopIfGoingOnBatteries(VARIANT_FALSE)) ||
        FAILED(settings->put_ExecutionTimeLimit(noLimit.get())) ||
        FAILED(settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW))) return E_FAIL;
    ComPtr<ITriggerCollection> triggers;
    ComPtr<ITrigger> trigger;
    ComPtr<ILogonTrigger> logon;
    if (FAILED(definition->get_Triggers(&triggers)) ||
        FAILED(triggers->Create(TASK_TRIGGER_LOGON, &trigger)) ||
        FAILED(trigger.As(&logon)) || FAILED(logon->put_UserId(sid.get()))) return E_FAIL;
    ComPtr<IActionCollection> actions;
    ComPtr<IAction> action;
    ComPtr<IExecAction> exec;
    if (FAILED(definition->get_Actions(&actions)) ||
        FAILED(actions->Create(TASK_ACTION_EXEC, &action)) || FAILED(action.As(&exec)))
        return E_FAIL;
    const Bstr executable(*executablePath);
    const Bstr directory(ParentDirectory(*executablePath));
    const Bstr arguments(L"");
    if (!executable || !directory || !arguments ||
        FAILED(exec->put_Path(executable.get())) ||
        FAILED(exec->put_Arguments(arguments.get())) ||
        FAILED(exec->put_WorkingDirectory(directory.get()))) return E_FAIL;
    const Bstr name(taskName);
    const Bstr security(BuildStartupTaskSecurityDescriptor(userSid));
    if (!name || !security) return E_OUTOFMEMORY;
    VARIANT user, password, sddl;
    VariantInit(&user); VariantInit(&password); VariantInit(&sddl);
    user.vt = VT_BSTR; user.bstrVal = sid.get();
    sddl.vt = VT_BSTR; sddl.bstrVal = security.get();
    ComPtr<IRegisteredTask> registered;
    return root.RegisterTaskDefinition(
        name.get(), definition.Get(), TASK_CREATE_OR_UPDATE | TASK_DONT_ADD_PRINCIPAL_ACE,
        user, password, TASK_LOGON_INTERACTIVE_TOKEN, sddl, &registered);
}

bool BstrEquals(BSTR value, std::wstring_view expected) noexcept
{
    return value ? std::wstring_view(value, SysStringLen(value)) == expected
                 : expected.empty();
}

bool IdentityMatchesSid(BSTR identity, std::wstring_view expectedSid)
{
    if (!identity) return false;
    if (BstrEquals(identity, expectedSid)) return true;

    DWORD sidSize{};
    DWORD domainSize{};
    SID_NAME_USE use{};
    LookupAccountNameW(nullptr, identity, nullptr, &sidSize, nullptr, &domainSize, &use);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !sidSize) return false;
    std::vector<std::byte> resolvedSid(sidSize);
    std::vector<wchar_t> domain(domainSize ? domainSize : 1);
    if (!LookupAccountNameW(nullptr, identity, resolvedSid.data(), &sidSize,
                            domain.data(), &domainSize, &use)) return false;

    PSID expectedRaw{};
    const std::wstring expected(expectedSid);
    if (!ConvertStringSidToSidW(expected.c_str(), &expectedRaw)) return false;
    const bool matches = EqualSid(resolvedSid.data(), expectedRaw) != FALSE;
    LocalFree(expectedRaw);
    return matches;
}

bool EquivalentDacl(std::wstring_view actual, std::wstring_view expected) noexcept
{
    PSECURITY_DESCRIPTOR actualDescriptor{}, expectedDescriptor{};
    const std::wstring actualOwned(actual), expectedOwned(expected);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            actualOwned.c_str(), SDDL_REVISION_1, &actualDescriptor, nullptr) ||
        !ConvertStringSecurityDescriptorToSecurityDescriptorW(
            expectedOwned.c_str(), SDDL_REVISION_1, &expectedDescriptor, nullptr)) {
        if (actualDescriptor) LocalFree(actualDescriptor);
        if (expectedDescriptor) LocalFree(expectedDescriptor);
        return false;
    }
    PACL actualAcl{}, expectedAcl{};
    BOOL actualPresent{}, expectedPresent{}, defaulted{};
    SECURITY_DESCRIPTOR_CONTROL control{};
    DWORD revision{};
    const bool available = GetSecurityDescriptorDacl(
            actualDescriptor, &actualPresent, &actualAcl, &defaulted) &&
        GetSecurityDescriptorDacl(
            expectedDescriptor, &expectedPresent, &expectedAcl, &defaulted) &&
        GetSecurityDescriptorControl(actualDescriptor, &control, &revision) &&
        actualPresent && expectedPresent && actualAcl && expectedAcl &&
        (control & SE_DACL_PROTECTED) != 0;
    bool equivalent = available && actualAcl->AceCount == expectedAcl->AceCount;
    for (DWORD expectedIndex = 0; equivalent && expectedIndex < expectedAcl->AceCount;
         ++expectedIndex) {
        void* expectedRaw{};
        if (!GetAce(expectedAcl, expectedIndex, &expectedRaw)) { equivalent = false; break; }
        const auto* expectedAce = static_cast<const ACCESS_ALLOWED_ACE*>(expectedRaw);
        if (expectedAce->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) {
            equivalent = false;
            break;
        }
        const PSID expectedSid = const_cast<DWORD*>(&expectedAce->SidStart);
        bool found{};
        for (DWORD actualIndex = 0; actualIndex < actualAcl->AceCount; ++actualIndex) {
            void* actualRaw{};
            if (!GetAce(actualAcl, actualIndex, &actualRaw)) continue;
            const auto* actualAce = static_cast<const ACCESS_ALLOWED_ACE*>(actualRaw);
            if (actualAce->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
                actualAce->Header.AceFlags == expectedAce->Header.AceFlags &&
                actualAce->Mask == expectedAce->Mask &&
                EqualSid(const_cast<DWORD*>(&actualAce->SidStart), expectedSid)) {
                found = true;
                break;
            }
        }
        equivalent = found;
    }
    LocalFree(actualDescriptor);
    LocalFree(expectedDescriptor);
    return equivalent;
}

bool ValidateDefinition(IRegisteredTask& task, std::wstring_view sid,
                        std::wstring_view path)
{
    VARIANT_BOOL enabled{};
    if (FAILED(task.get_Enabled(&enabled)) || enabled == VARIANT_FALSE) return false;
    ComPtr<ITaskDefinition> definition;
    ComPtr<IPrincipal> principal;
    BSTR user{};
    TASK_LOGON_TYPE logonType{};
    TASK_RUNLEVEL_TYPE runLevel{};
    const bool validPrincipal = SUCCEEDED(task.get_Definition(&definition)) &&
        SUCCEEDED(definition->get_Principal(&principal)) &&
        SUCCEEDED(principal->get_UserId(&user)) && IdentityMatchesSid(user, sid) &&
        SUCCEEDED(principal->get_LogonType(&logonType)) &&
        logonType == TASK_LOGON_INTERACTIVE_TOKEN &&
        SUCCEEDED(principal->get_RunLevel(&runLevel)) && runLevel == TASK_RUNLEVEL_HIGHEST;
    SysFreeString(user);
    if (!validPrincipal) return false;
    ComPtr<ITaskSettings> settings;
    VARIANT_BOOL disallowOnBattery{}, stopOnBattery{}, settingsEnabled{};
    TASK_INSTANCES_POLICY instances{};
    BSTR executionLimit{};
    const bool validSettings = SUCCEEDED(definition->get_Settings(&settings)) &&
        SUCCEEDED(settings->get_Enabled(&settingsEnabled)) &&
        settingsEnabled != VARIANT_FALSE &&
        SUCCEEDED(settings->get_DisallowStartIfOnBatteries(&disallowOnBattery)) &&
        disallowOnBattery == VARIANT_FALSE &&
        SUCCEEDED(settings->get_StopIfGoingOnBatteries(&stopOnBattery)) &&
        stopOnBattery == VARIANT_FALSE &&
        SUCCEEDED(settings->get_ExecutionTimeLimit(&executionLimit)) &&
        BstrEquals(executionLimit, L"PT0S") &&
        SUCCEEDED(settings->get_MultipleInstances(&instances)) &&
        instances == TASK_INSTANCES_IGNORE_NEW;
    SysFreeString(executionLimit);
    if (!validSettings) return false;
    ComPtr<ITriggerCollection> triggers;
    LONG triggerCount{};
    ComPtr<ITrigger> trigger;
    TASK_TRIGGER_TYPE2 triggerType{};
    ComPtr<ILogonTrigger> logon;
    BSTR triggerUser{};
    VARIANT_BOOL triggerEnabled{};
    const bool validTrigger = SUCCEEDED(definition->get_Triggers(&triggers)) &&
        SUCCEEDED(triggers->get_Count(&triggerCount)) && triggerCount == 1 &&
        SUCCEEDED(triggers->get_Item(1, &trigger)) &&
        SUCCEEDED(trigger->get_Type(&triggerType)) && triggerType == TASK_TRIGGER_LOGON &&
        SUCCEEDED(trigger->get_Enabled(&triggerEnabled)) && triggerEnabled != VARIANT_FALSE &&
        SUCCEEDED(trigger.As(&logon)) && SUCCEEDED(logon->get_UserId(&triggerUser)) &&
        IdentityMatchesSid(triggerUser, sid);
    SysFreeString(triggerUser);
    if (!validTrigger) return false;
    ComPtr<IActionCollection> actions;
    LONG actionCount{};
    ComPtr<IAction> action;
    ComPtr<IExecAction> exec;
    BSTR actionPath{}, arguments{}, directory{};
    const std::wstring expectedDirectory = ParentDirectory(path);
    const bool validAction = SUCCEEDED(definition->get_Actions(&actions)) &&
        SUCCEEDED(actions->get_Count(&actionCount)) && actionCount == 1 &&
        SUCCEEDED(actions->get_Item(1, &action)) && SUCCEEDED(action.As(&exec)) &&
        SUCCEEDED(exec->get_Path(&actionPath)) && actionPath &&
        _wcsicmp(actionPath, std::wstring(path).c_str()) == 0 &&
        SUCCEEDED(exec->get_Arguments(&arguments)) && BstrEquals(arguments, L"") &&
        SUCCEEDED(exec->get_WorkingDirectory(&directory)) && directory &&
        _wcsicmp(directory, expectedDirectory.c_str()) == 0;
    SysFreeString(actionPath); SysFreeString(arguments); SysFreeString(directory);
    if (!validAction) return false;
    BSTR actualSecurity{};
    if (FAILED(task.GetSecurityDescriptor(DACL_SECURITY_INFORMATION, &actualSecurity)))
        return false;
    const std::wstring expectedSecurity = BuildStartupTaskSecurityDescriptor(sid);
    const bool securityMatches = actualSecurity &&
        EquivalentDacl(actualSecurity, expectedSecurity);
    SysFreeString(actualSecurity);
    return securityMatches;
}

std::wstring Quote(std::wstring_view argument)
{
    return std::wstring(L"\"").append(argument).append(L"\"");
}

struct WaitContext { HANDLE process{}; HWND owner{}; UINT message{}; };
DWORD WINAPI WaitForMaintenance(void* raw) noexcept
{
    const std::unique_ptr<WaitContext> context(static_cast<WaitContext*>(raw));
    const UniqueHandle process(context->process);
    DWORD exitCode = 1;
    if (WaitForSingleObject(process.get(), INFINITE) == WAIT_OBJECT_0)
        GetExitCodeProcess(process.get(), &exitCode);
    PostMessageW(context->owner, context->message,
                 static_cast<WPARAM>(exitCode == 0 ? StartupTaskCompletion::Succeeded
                                                  : StartupTaskCompletion::Failed), 0);
    return 0;
}
}

std::wstring BuildStartupTaskName(std::wstring_view userSid)
{
    return std::wstring(kTaskPrefix).append(userSid);
}

std::wstring BuildStartupTaskSecurityDescriptor(std::wstring_view userSid)
{
    return std::wstring(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FRFX;;;")
        .append(userSid).append(L")");
}

StartupTaskRequest ParseStartupTaskArguments(std::span<const std::wstring_view> arguments)
{
    StartupTaskRequest request;
    bool taskFound{}, sidFound{}, unexpected{};
    for (std::size_t index = 1; index < arguments.size(); ++index) {
        if (arguments[index] == kTaskArgument) {
            if (taskFound || index + 1 >= arguments.size()) return { StartupTaskCommand::Invalid };
            const auto operation = arguments[++index];
            if (operation == kQueryArgument) request.command = StartupTaskCommand::Query;
            else if (operation == kInstallArgument) request.command = StartupTaskCommand::Install;
            else if (operation == kRemoveArgument) request.command = StartupTaskCommand::Remove;
            else if (operation == kRemoveAllArgument) request.command = StartupTaskCommand::RemoveAll;
            else return { StartupTaskCommand::Invalid };
            taskFound = true;
        } else if (arguments[index] == kRequesterSidArgument) {
            if (sidFound || index + 1 >= arguments.size() ||
                !IsValidSidText(arguments[index + 1])) return { StartupTaskCommand::Invalid };
            request.requesterSid = arguments[++index];
            sidFound = true;
        } else unexpected = true;
    }
    if (!taskFound || unexpected) return { StartupTaskCommand::Invalid };
    if (request.command == StartupTaskCommand::Query ||
        request.command == StartupTaskCommand::RemoveAll)
        return sidFound ? StartupTaskRequest{ StartupTaskCommand::Invalid } : request;
    return sidFound ? request : StartupTaskRequest{ StartupTaskCommand::Invalid };
}

StartupTaskRequest ReadStartupTaskRequest() noexcept
{
    try {
        int count{};
        wchar_t** values = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!values || count <= 0) {
            if (values) LocalFree(values);
            return {};
        }
        const LocalArgumentList owned(values);
        std::vector<std::wstring_view> arguments;
        for (int index = 0; index < count; ++index) arguments.emplace_back(values[index]);
        bool requested{};
        for (const auto argument : arguments) if (argument == kTaskArgument) requested = true;
        return requested ? ParseStartupTaskArguments(arguments) : StartupTaskRequest{};
    } catch (...) { return { StartupTaskCommand::Invalid }; }
}

int RunStartupTaskMaintenance(const StartupTaskRequest& request) noexcept
{
    try {
        if (request.command == StartupTaskCommand::Query) {
            switch (QueryStartupTaskState()) {
            case StartupTaskState::Valid: return 0;
            case StartupTaskState::Missing: return 1;
            case StartupTaskState::Invalid: return 2;
            case StartupTaskState::Error: return 3;
            }
        }
        if (!CurrentProcessIsElevated() || !IsInstalledBuild()) return 2;
        const auto currentSid = CurrentUserSid();
        if (!currentSid) return 3;
        if (request.command != StartupTaskCommand::RemoveAll &&
            _wcsicmp(currentSid->c_str(), request.requesterSid.c_str()) != 0) return 3;
        const ComApartment apartment;
        ComPtr<ITaskService> service;
        ComPtr<ITaskFolder> root;
        if (!apartment.Ready() || !ConnectTaskService(service, root)) return 4;
        HRESULT result = E_INVALIDARG;
        if (request.command == StartupTaskCommand::Install)
            result = RegisterTask(*service.Get(), *root.Get(), BuildStartupTaskName(*currentSid), *currentSid);
        else if (request.command == StartupTaskCommand::Remove)
            result = DeleteTask(*root.Get(), BuildStartupTaskName(*currentSid));
        else if (request.command == StartupTaskCommand::RemoveAll)
            result = DeleteAllTasks(*root.Get());
        return SUCCEEDED(result) ? 0 : 5;
    } catch (...) { return 6; }
}

StartupTaskState QueryStartupTaskState() noexcept
{
    try {
        if (!IsInstalledBuild()) return StartupTaskState::Missing;
        const auto sid = CurrentUserSid();
        const auto path = InstalledExecutablePath();
        if (!sid || !path) return StartupTaskState::Error;
        const ComApartment apartment;
        ComPtr<ITaskService> service;
        ComPtr<ITaskFolder> root;
        if (!apartment.Ready() || !ConnectTaskService(service, root)) return StartupTaskState::Error;
        const Bstr name(BuildStartupTaskName(*sid));
        ComPtr<IRegisteredTask> task;
        const HRESULT result = root->GetTask(name.get(), &task);
        if (result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || result == kTaskNotFound)
            return StartupTaskState::Missing;
        if (FAILED(result)) return StartupTaskState::Error;
        return ValidateDefinition(*task.Get(), *sid, *path)
            ? StartupTaskState::Valid : StartupTaskState::Invalid;
    } catch (...) { return StartupTaskState::Error; }
}

StartupTaskLaunchResult LaunchStartupTaskMaintenanceAsync(
    bool install, HWND owner, UINT completionMessage) noexcept
{
    try {
        if (!IsInstalledBuild()) return StartupTaskLaunchResult::Failed;
        const auto sid = CurrentUserSid();
        const auto executable = CurrentExecutablePath();
        if (!sid || !executable) return StartupTaskLaunchResult::Failed;
        std::wstring parameters(L"--startup-task ");
        parameters.append(install ? kInstallArgument : kRemoveArgument);
        parameters.append(L" --requester-sid ").append(Quote(*sid));
        SHELLEXECUTEINFOW execute{};
        execute.cbSize = sizeof(execute);
        execute.fMask = SEE_MASK_NOCLOSEPROCESS;
        // The tray controller is hidden; do not use it as the UAC prompt's owner.
        execute.lpVerb = L"runas";
        execute.lpFile = executable->c_str();
        execute.lpParameters = parameters.c_str();
        execute.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&execute))
            return GetLastError() == ERROR_CANCELLED ? StartupTaskLaunchResult::Cancelled
                                                     : StartupTaskLaunchResult::Failed;
        auto context = std::make_unique<WaitContext>();
        context->process = execute.hProcess;
        context->owner = owner;
        context->message = completionMessage;
        const UniqueHandle thread(CreateThread(
            nullptr, 0, WaitForMaintenance, context.get(), 0, nullptr));
        if (!thread) {
            CloseHandle(execute.hProcess);
            return StartupTaskLaunchResult::Failed;
        }
        context.release();
        return StartupTaskLaunchResult::Started;
    } catch (...) { return StartupTaskLaunchResult::Failed; }
}
}
