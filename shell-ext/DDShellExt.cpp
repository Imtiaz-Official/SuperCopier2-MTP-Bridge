// DDShellExt.cpp : Implementation of CDDShellExt

#include "tchar.h"
#include "DDShellExt.h"
#include "ClientCatchcopy.h"
#include "../src/mtp_shell_map.h"
#include "../src/sc2_ipc.h"

#include <Shlwapi.h>

extern HINSTANCE g_hInst;
extern long g_cDllRef;

CDDShellExt::CDDShellExt(): fFromExplorer(false), fUseSC2(false), m_cRef(1)
{
	fDestDir[0]=0;
	InterlockedIncrement(&g_cDllRef);
}

CDDShellExt::~CDDShellExt()
{
    InterlockedDecrement(&g_cDllRef);
}

// Query to the interface the component supported.
IFACEMETHODIMP CDDShellExt::QueryInterface(REFIID riid, void **ppv)
{
  if(riid == IID_IUnknown || riid == IID_IContextMenu)
    {
        *ppv = static_cast<IContextMenu*>(this);
    }
    else if (riid == IID_IShellExtInit)
    {
        *ppv = static_cast<IShellExtInit*>(this);
    }
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    reinterpret_cast<IUnknown*>(*ppv)->AddRef();
    return S_OK;
}

// Increase the reference count for an interface on an object.
IFACEMETHODIMP_(ULONG) CDDShellExt::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

// Decrease the reference count for an interface on an object.
IFACEMETHODIMP_(ULONG) CDDShellExt::Release()
{
    ULONG cRef = InterlockedDecrement(&m_cRef);
    if (0 == cRef)
        delete this;
    return cRef;
}

STDMETHODIMP CDDShellExt::Initialize(LPCITEMIDLIST pidlFolder,LPDATAOBJECT pDO,HKEY hProgID)
{
	(void)hProgID;
	fUseSC2 = false;
	{
		sc2::Client sc;
		if (sc.connect() && sc.isAlive())
		{
			fUseSC2 = true;
		}
	}
	if (!fUseSC2)
	{
		if(!connected || !m_ac.isConnected())
		{
			bool b = m_ac.connectToServer();
			if (b==true)
				connected=true;
			else
				return E_FAIL;
		}
	}

	fDestDir[0]=0;
	std::wstring mappedDest;
	if (!tryMapPidlToPath(pidlFolder, mappedDest) || mappedDest.size() >= 512)
	{
		return E_FAIL;
	}
	wcscpy_s(fDestDir, 512, mappedDest.c_str());

	IEnumFORMATETC *en=NULL;
	FORMATETC fmt2;
	WCHAR fmtName[256]=L"\0";
	fFromExplorer=false;
	if (SUCCEEDED(pDO->EnumFormatEtc(DATADIR_GET,&en)) && en)
	{
		while(en->Next(1,&fmt2,NULL)==S_OK){
			GetClipboardFormatName(fmt2.cfFormat,fmtName,256);
			if (!wcscmp(fmtName,CFSTR_SHELLIDLIST)) fFromExplorer=true;
		}
		en->Release();
	}

	std::vector<std::wstring> extracted;
	bool usedMtp = false;
	if (!extractSourcesFromDataObject(pDO, extracted, usedMtp) || extracted.empty())
	{
		return E_INVALIDARG;
	}

	for (size_t i=0; i<extracted.size(); ++i)
	{
		if (extracted[i].size() < MAX_STR_LEN)
			sources.push_back(const_cast<wchar_t*>(extracted[i].c_str()));
	}

	return S_OK;
}

STDMETHODIMP CDDShellExt::QueryContextMenu(HMENU hmenu,UINT uMenuIndex,UINT uidFirstCmd,UINT uidLastCmd,UINT uFlags)
{
	(void)uidLastCmd;
	if (uFlags&CMF_DEFAULTONLY)
		return MAKE_HRESULT(SEVERITY_SUCCESS,FACILITY_NULL,0);

	int x=uidFirstCmd;
	if (fUseSC2)
	{
		sc2::Client sc;
		std::wstring copyTxt = L"SuperCopier2 Copy here";
		std::wstring moveTxt = L"SuperCopier2 Move here";
		bool scEnabled = true;
		if (sc.connect() && sc.isAlive())
		{
			std::wstring s51 = sc.getLocString(51);
			std::wstring s52 = sc.getLocString(52);
			if (!s51.empty()) copyTxt = s51;
			if (!s52.empty()) moveTxt = s52;
			scEnabled = sc.isEnabled();
		}
		InsertMenu(hmenu,uMenuIndex++,MF_STRING|MF_BYPOSITION,x++,copyTxt.c_str());
		InsertMenu(hmenu,uMenuIndex++,MF_STRING|MF_BYPOSITION,x++,moveTxt.c_str());

		if (scEnabled)
		{
			int defItem=GetMenuDefaultItem(hmenu,false,0);
			if (defItem==1 && fFromExplorer)
				SetMenuDefaultItem(hmenu,uidFirstCmd,false);
			else if (defItem==2)
				SetMenuDefaultItem(hmenu,uidFirstCmd+1,false);
		}
		return MAKE_HRESULT(SEVERITY_SUCCESS,FACILITY_NULL,2);
	}

	if(!m_ac.isConnected())
	{
		if(!m_ac.connectToServer())
			return E_FAIL;
	}

    InsertMenu(hmenu,uMenuIndex++,MF_STRING|MF_BYPOSITION,x++,L"Copy with advanced software");
    InsertMenu(hmenu,uMenuIndex++,MF_STRING|MF_BYPOSITION,x++,L"Move with advanced software");

	int defItem=GetMenuDefaultItem(hmenu,false,0);
	if (defItem==1) // 1: Copy
	{
		if (fFromExplorer)
			SetMenuDefaultItem(hmenu,uidFirstCmd,false);
	}
	else if (defItem==2) //2: Move
	{
		SetMenuDefaultItem(hmenu,uidFirstCmd+1,false);
	}
	return MAKE_HRESULT(SEVERITY_SUCCESS,FACILITY_NULL,2);
}


STDMETHODIMP CDDShellExt::InvokeCommand ( LPCMINVOKECOMMANDINFO pInfo )
{
	if(HIWORD(pInfo->lpVerb))
		return E_INVALIDARG;
	int cmd = LOWORD(pInfo->lpVerb);
	if (cmd != 0 && cmd != 1) return S_OK;

	if (fUseSC2)
	{
		std::vector<std::wstring> vec;
		for (int i=0; i<sources.size(); ++i)
		{
			if (sources.at(i)) vec.push_back(sources.at(i));
		}
		if (!sc2::sendTransfer(vec, fDestDir, cmd == 1))
			return E_FAIL;
		return S_OK;
	}

	switch(cmd)
	{
		case 0:// copy
			if(!m_ac.addCopyWithDestination(sources,fDestDir))
				return E_FAIL;
		break;
		case 1:// move
			if(!m_ac.addMoveWithDestination(sources,fDestDir))
				return E_FAIL;
		break;
		default :
			return S_OK;
	}
	return S_OK;
}
