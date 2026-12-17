// SPDX-License-Identifier: Apache-2.0
#include "process.hpp"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <memory>
#include <system_error>
#include <type_traits>

namespace peachpup::runtime::platform {
namespace {

std::wstring quote(const std::wstring& argument) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (const auto character : argument) {
        if (character == L'\\') {
            ++slashes;
            continue;
        }
        result.append(character == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        result.push_back(character);
        slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

struct Handle {
    HANDLE value;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

[[noreturn]] void fail(const char* operation) {
    throw std::system_error(GetLastError(), std::system_category(), operation);
}

} // namespace

int run_process(const std::vector<std::string>& arguments, const std::filesystem::path& log) {
    std::wstring command;
    for (const auto& argument : arguments) {
        if (!command.empty()) command.push_back(L' ');
        command += quote(std::filesystem::path(std::u8string(argument.begin(), argument.end())).wstring());
    }
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const Handle output{CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                    &attributes, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (output.value == INVALID_HANDLE_VALUE) fail("Opening process log");
    const Handle input{CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ,
                                   &attributes, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (input.value == INVALID_HANDLE_VALUE) fail("Opening child process input");

    SIZE_T attribute_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
    if (attribute_size == 0) fail("Sizing child process attributes");
    std::vector<unsigned char> attribute_memory(attribute_size);
    const auto attributes_list =
        reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_memory.data());
    if (!InitializeProcThreadAttributeList(attributes_list, 1, 0, &attribute_size)) {
        fail("Initializing child process attributes");
    }
    const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                          decltype(&DeleteProcThreadAttributeList)> attributes_guard(
        attributes_list, DeleteProcThreadAttributeList);
    HANDLE inherited[] = {input.value, output.value};
    if (!UpdateProcThreadAttribute(attributes_list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherited, sizeof(inherited), nullptr, nullptr)) {
        fail("Selecting child process handles");
    }

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.value;
    startup.StartupInfo.hStdOutput = output.value;
    startup.StartupInfo.hStdError = output.value;
    startup.lpAttributeList = attributes_list;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                        nullptr, nullptr, &startup.StartupInfo, &process)) fail("Starting child process");
    const Handle child{process.hProcess};
    const Handle thread{process.hThread};
    if (WaitForSingleObject(child.value, INFINITE) != WAIT_OBJECT_0) fail("Waiting for child process");
    DWORD result;
    if (!GetExitCodeProcess(child.value, &result)) fail("Reading child process result");
    return static_cast<int>(result);
}

} // namespace peachpup::runtime::platform
