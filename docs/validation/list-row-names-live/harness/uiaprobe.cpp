// What a screen reader gets from a window through UI Automation (live check
// of the clipboard's and the launcher's row names, 2026-12-02):
//   uiaprobe tree <hwnd> <out.txt>             the window's elements: type, name,
//                                              description, actions, selected
//   uiaprobe listen <pid> <ms> <out.txt>       notifications (what Accessible.announce
//                                              raises) from that process, for ms
//   uiaprobe invoke <hwnd> <name>              a list item's default action, as a
//                                              screen reader's Enter / double tap
//   uiaprobe setvalue <hwnd> <text>            the first edit box's text
// Built (in scripts\devshell.ps1) as build\live-list-names\uiaprobe.exe:
//   cl /nologo /EHsc /std:c++20 /utf-8 /D_CRT_SECURE_NO_WARNINGS uiaprobe.cpp ole32.lib oleaut32.lib
#include <windows.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace {

std::string utf8(const std::wstring& text)
{
    if (text.empty())
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring bstr(BSTR value)
{
    std::wstring out = value ? std::wstring(value, SysStringLen(value)) : std::wstring();
    SysFreeString(value);
    return out;
}

std::wstring stringProperty(IUIAutomationElement* element, PROPERTYID id)
{
    VARIANT value;
    VariantInit(&value);
    std::wstring out;
    if (SUCCEEDED(element->GetCurrentPropertyValue(id, &value)) && value.vt == VT_BSTR && value.bstrVal)
        out.assign(value.bstrVal, SysStringLen(value.bstrVal));
    VariantClear(&value);
    return out;
}

bool boolProperty(IUIAutomationElement* element, PROPERTYID id)
{
    VARIANT value;
    VariantInit(&value);
    const bool yes = SUCCEEDED(element->GetCurrentPropertyValue(id, &value)) && value.vt == VT_BOOL && value.boolVal == VARIANT_TRUE;
    VariantClear(&value);
    return yes;
}

const char* typeName(CONTROLTYPEID type)
{
    switch (type) {
    case UIA_ListControlTypeId: return "List";
    case UIA_ListItemControlTypeId: return "ListItem";
    case UIA_GroupControlTypeId: return "Group";
    case UIA_PaneControlTypeId: return "Pane";
    case UIA_WindowControlTypeId: return "Window";
    case UIA_EditControlTypeId: return "Edit";
    case UIA_ButtonControlTypeId: return "Button";
    case UIA_TextControlTypeId: return "Text";
    case UIA_ImageControlTypeId: return "Image";
    case UIA_TabControlTypeId: return "Tab";
    case UIA_TabItemControlTypeId: return "TabItem";
    case UIA_ScrollBarControlTypeId: return "ScrollBar";
    case UIA_CheckBoxControlTypeId: return "CheckBox";
    default: return "Other";
    }
}

std::string describe(IUIAutomationElement* e)
{
    CONTROLTYPEID type = 0;
    e->get_CurrentControlType(&type);
    BSTR name = nullptr;
    e->get_CurrentName(&name);
    std::string line = std::string(typeName(type)) + " [" + utf8(bstr(name)) + "]";
    const std::wstring full = stringProperty(e, UIA_FullDescriptionPropertyId);
    const std::wstring help = stringProperty(e, UIA_HelpTextPropertyId);
    if (!full.empty())
        line += " description [" + utf8(full) + "]";
    if (!help.empty())
        line += " help [" + utf8(help) + "]";
    if (boolProperty(e, UIA_IsInvokePatternAvailablePropertyId))
        line += " invoke";
    const std::wstring action = stringProperty(e, UIA_LegacyIAccessibleDefaultActionPropertyId);
    if (!action.empty())
        line += " action [" + utf8(action) + "]";
    if (boolProperty(e, UIA_IsSelectionItemPatternAvailablePropertyId) && boolProperty(e, UIA_SelectionItemIsSelectedPropertyId))
        line += " selected";
    return line;
}

void walk(IUIAutomationTreeWalker* walker, IUIAutomationElement* e, int depth, FILE* out, int& lines)
{
    if (depth > 40 || lines > 4000)
        return;
    std::fprintf(out, "%s%s\n", std::string(depth * 2, ' ').c_str(), describe(e).c_str());
    ++lines;
    ComPtr<IUIAutomationElement> child;
    walker->GetFirstChildElement(e, &child);
    while (child) {
        walk(walker, child.Get(), depth + 1, out, lines);
        ComPtr<IUIAutomationElement> next;
        walker->GetNextSiblingElement(child.Get(), &next);
        child = next;
    }
}

class Notifications : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                          IUIAutomationNotificationEventHandler>
{
public:
    Notifications(int pid, FILE* out) : m_pid(pid), m_out(out), m_start(std::chrono::steady_clock::now()) { }
    HRESULT STDMETHODCALLTYPE HandleNotificationEvent(IUIAutomationElement* sender, NotificationKind kind,
        NotificationProcessing processing, BSTR displayString, BSTR activityId) override
    {
        int pid = 0;
        sender->get_CurrentProcessId(&pid);
        if (pid != m_pid)
            return S_OK;
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - m_start).count();
        const std::wstring said(displayString ? displayString : L"", displayString ? SysStringLen(displayString) : 0);
        const std::wstring activity(activityId ? activityId : L"", activityId ? SysStringLen(activityId) : 0);
        const std::string from = describe(sender);
        std::lock_guard lock(m_mutex);
        std::fprintf(m_out, "%lld ms: said [%s] kind %d processing %d activity [%s] from %s\n", static_cast<long long>(ms),
            utf8(said).c_str(), kind, processing, utf8(activity).c_str(), from.c_str());
        std::fflush(m_out);
        return S_OK;
    }

private:
    int m_pid;
    FILE* m_out;
    std::chrono::steady_clock::time_point m_start;
    std::mutex m_mutex;
};

ComPtr<IUIAutomationElement> listItem(IUIAutomation* uia, IUIAutomationElement* root, const std::wstring& name)
{
    VARIANT type;
    type.vt = VT_I4;
    type.lVal = UIA_ListItemControlTypeId;
    ComPtr<IUIAutomationCondition> isItem;
    uia->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &isItem);
    ComPtr<IUIAutomationElementArray> items;
    root->FindAll(TreeScope_Descendants, isItem.Get(), &items);
    int count = 0;
    if (items)
        items->get_Length(&count);
    for (int i = 0; i < count; ++i) {
        ComPtr<IUIAutomationElement> item;
        items->GetElement(i, &item);
        BSTR itemName = nullptr;
        item->get_CurrentName(&itemName);
        if (bstr(itemName) == name)
            return item;
    }
    return nullptr;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc < 3)
        return 2;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))))
        return 3;
    const std::wstring command = argv[1];
    if (command == L"tree" && argc >= 4) {
        const auto window = reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(argv[2])));
        ComPtr<IUIAutomationElement> root;
        if (FAILED(uia->ElementFromHandle(window, &root)) || !root)
            return 4;
        FILE* out = _wfopen(argv[3], L"wb");
        if (!out)
            return 5;
        ComPtr<IUIAutomationTreeWalker> walker;
        uia->get_RawViewWalker(&walker);
        int lines = 0;
        walk(walker.Get(), root.Get(), 0, out, lines);
        std::fclose(out);
        return 0;
    }
    if (command == L"listen" && argc >= 5) {
        ComPtr<IUIAutomation5> uia5;
        if (FAILED(uia.As(&uia5)))
            return 6;
        FILE* out = _wfopen(argv[4], L"wb");
        if (!out)
            return 5;
        ComPtr<IUIAutomationElement> desktop;
        uia->GetRootElement(&desktop);
        auto handler = Microsoft::WRL::Make<Notifications>(_wtoi(argv[2]), out);
        if (FAILED(uia5->AddNotificationEventHandler(desktop.Get(), TreeScope_Subtree, nullptr, handler.Get())))
            return 7;
        std::fprintf(out, "listening\n");
        std::fflush(out);
        std::this_thread::sleep_for(std::chrono::milliseconds(_wtoi(argv[3])));
        uia5->RemoveNotificationEventHandler(desktop.Get(), handler.Get());
        std::fclose(out);
        return 0;
    }
    if (command == L"setvalue" && argc >= 4) { // the window's first edit box, as typed (no input method in the way)
        const auto window = reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(argv[2])));
        ComPtr<IUIAutomationElement> root;
        if (FAILED(uia->ElementFromHandle(window, &root)) || !root)
            return 4;
        VARIANT type;
        type.vt = VT_I4;
        type.lVal = UIA_EditControlTypeId;
        ComPtr<IUIAutomationCondition> isEdit;
        uia->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &isEdit);
        ComPtr<IUIAutomationElement> edit;
        root->FindFirst(TreeScope_Descendants, isEdit.Get(), &edit);
        ComPtr<IUIAutomationValuePattern> value;
        if (!edit || FAILED(edit->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&value))) || !value) {
            std::printf("no edit box\n");
            return 8;
        }
        BSTR text = SysAllocString(argv[3]);
        const HRESULT result = value->SetValue(text);
        SysFreeString(text);
        std::printf("set: 0x%08lx\n", static_cast<unsigned long>(result));
        return SUCCEEDED(result) ? 0 : 9;
    }
    if (command == L"invoke" && argc >= 4) {
        const auto window = reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(argv[2])));
        ComPtr<IUIAutomationElement> root;
        if (FAILED(uia->ElementFromHandle(window, &root)) || !root)
            return 4;
        ComPtr<IUIAutomationElement> item = listItem(uia.Get(), root.Get(), argv[3]);
        if (!item) {
            std::printf("no such list item\n");
            return 8;
        }
        ComPtr<IUIAutomationInvokePattern> invoke;
        if (SUCCEEDED(item->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke))) && invoke) {
            std::printf("invoke: 0x%08lx\n", static_cast<unsigned long>(invoke->Invoke()));
            return 0;
        }
        ComPtr<IUIAutomationLegacyIAccessiblePattern> legacy;
        if (SUCCEEDED(item->GetCurrentPatternAs(UIA_LegacyIAccessiblePatternId, IID_PPV_ARGS(&legacy))) && legacy) {
            std::printf("default action: 0x%08lx\n", static_cast<unsigned long>(legacy->DoDefaultAction()));
            return 0;
        }
        std::printf("no action\n");
        return 9;
    }
    return 2;
}
