#pragma once

class m_IDirectInputX final : public IDirectInput7A, public IDirectInput7W, AddressLookupTableDinputObject<m_IDirectInputX>, ModuleObjectCount::CountedObject
{
public:
	// Factory traits
	static inline const CLSID wrapper_clsid = CLSID_DirectInput;

	static inline const CLSID proxy_clsid = CLSID_DirectInput8;
	using proxy_type = IDirectInput8A;

	static inline REFIID GetCompatibleIID(REFIID riid)
	{
		return
			riid == IID_IDirectInputW || riid == IID_IDirectInput2W || riid == IID_IDirectInput7W
			? IID_IDirectInput8W
			: riid == IID_IDirectInputA || riid == IID_IDirectInput2A || riid == IID_IDirectInput7A || riid == IID_IUnknown
			? IID_IDirectInput8A
			: riid;
	}

private:
	proxy_type* ProxyInterface;
	IDirectInput8A* ProxyInterfaceA = nullptr; // Non-owning alias
	IDirectInput8W* ProxyInterfaceW = nullptr; // Non-owning alias

	ULONG RefCount = 1;

	// Requested DirectInput version - used to alter behaviour by requested version
	DWORD diVersion = 0;

	const GUID DeviceIID;

	template <class T, class V, class D, class D_Old>
	inline HRESULT EnumDevicesX(T* ProxyInterfaceT, DWORD, V, LPVOID, DWORD);

	template <class T, class V>
	inline HRESULT FindDeviceX(T* ProxyInterfaceT, REFGUID rguidClass, V ptszName, LPGUID pguidInstance);

public:
	m_IDirectInputX(proxy_type *aOriginal, REFIID riid)
		: AddressLookupTableDinputObject(aOriginal)
		, ProxyInterface(aOriginal), DeviceIID(GetCompatibleIID(riid))
	{
		LOG_LIMIT(3, "Creating interface " << __FUNCTION__ << " (" << this << ") " << DeviceIID);

		ProxyInterface->QueryInterface(IID_IDirectInput8A, reinterpret_cast<LPVOID*>(&ProxyInterfaceA));
		ProxyInterface->QueryInterface(IID_IDirectInput8W, reinterpret_cast<LPVOID*>(&ProxyInterfaceW));

		if (!IsSameComObject(ProxyInterfaceA, ProxyInterfaceW))
		{
			Logging::Log() << __FUNCTION__ << " Warning: ProxyInterfaceA and ProxyInterfaceW identities don't match: " <<  ProxyInterfaceA << " " << ProxyInterfaceW;
			if (!ProxyInterfaceA)
			{
				ProxyInterfaceW->QueryInterface(IID_IUnknown, reinterpret_cast<LPVOID*>(&ProxyInterfaceA));
			}
			if (!ProxyInterfaceW)
			{
				ProxyInterfaceA->QueryInterface(IID_IUnknown, reinterpret_cast<LPVOID*>(&ProxyInterfaceW));
			}
		}
	}
	~m_IDirectInputX()
	{
		LOG_LIMIT(3, __FUNCTION__ << " (" << this << ")" << " deleting interface!");

		ProxyInterfaceA->Release();
		ProxyInterfaceW->Release();
		ProxyInterface->Release();
	}

	/*** IUnknown methods ***/
	IFACEMETHOD(QueryInterface) (THIS_ REFIID riid, LPVOID FAR * ppvObj) override;
	IFACEMETHOD_(ULONG, AddRef)(THIS) override;
	IFACEMETHOD_(ULONG, Release)(THIS) override;

	/*** IDirectInput methods ***/
	IFACEMETHOD(CreateDevice)(THIS_ REFGUID rguid, LPDIRECTINPUTDEVICEA *lplpDirectInputDevice, LPUNKNOWN pUnkOuter) override
	{
		return CreateDeviceEx(rguid, IID_IDirectInputDeviceA, reinterpret_cast<LPVOID*>(lplpDirectInputDevice), pUnkOuter);
	}
	IFACEMETHOD(CreateDevice)(THIS_ REFGUID rguid, LPDIRECTINPUTDEVICEW *lplpDirectInputDevice, LPUNKNOWN pUnkOuter) override
	{
		return CreateDeviceEx(rguid, IID_IDirectInputDeviceW, reinterpret_cast<LPVOID*>(lplpDirectInputDevice), pUnkOuter);
	}

	IFACEMETHOD(EnumDevices)(THIS_ DWORD dwDevType, LPDIENUMDEVICESCALLBACKA lpCallback, LPVOID pvRef, DWORD dwFlags) override
	{
		return EnumDevicesX<IDirectInput8A, LPDIENUMDEVICESCALLBACKA, DIDEVICEINSTANCEA, DIDEVICEINSTANCE_DX3A>(ProxyInterfaceA, dwDevType, lpCallback, pvRef, dwFlags);
	}
	IFACEMETHOD(EnumDevices)(THIS_ DWORD dwDevType, LPDIENUMDEVICESCALLBACKW lpCallback, LPVOID pvRef, DWORD dwFlags) override
	{
		return EnumDevicesX<IDirectInput8W, LPDIENUMDEVICESCALLBACKW, DIDEVICEINSTANCEW, DIDEVICEINSTANCE_DX3W>(ProxyInterfaceW, dwDevType, lpCallback, pvRef, dwFlags);
	}
	IFACEMETHOD(GetDeviceStatus)(THIS_ REFGUID) override;
	IFACEMETHOD(RunControlPanel)(THIS_ HWND, DWORD) override;
	IFACEMETHOD(Initialize)(THIS_ HINSTANCE, DWORD) override;

	/*** IDirectInput2 methods ***/
	IFACEMETHOD(FindDevice)(THIS_ REFGUID rguidClass, LPCSTR ptszName, LPGUID pguidInstance) override
	{
		return FindDeviceX<IDirectInput8A, LPCSTR>(ProxyInterfaceA, rguidClass, ptszName, pguidInstance);
	}
	IFACEMETHOD(FindDevice)(THIS_ REFGUID rguidClass, LPCWSTR ptszName, LPGUID pguidInstance) override
	{
		return FindDeviceX<IDirectInput8W, LPCWSTR>(ProxyInterfaceW, rguidClass, ptszName, pguidInstance);
	}

	/*** IDirectInput7 methods ***/
	IFACEMETHOD(CreateDeviceEx)(THIS_ REFGUID rguid, REFIID riid, LPVOID *ppvObj, LPUNKNOWN pUnkOuter) override;

	// Helper functions
	void SetVersion(DWORD dwVersion)
	{
		diVersion = dwVersion;
	}
};
