/**
* Copyright (C) 2026 Elisha Riedlinger
*
* This software is  provided 'as-is', without any express  or implied  warranty. In no event will the
* authors be held liable for any damages arising from the use of this software.
* Permission  is granted  to anyone  to use  this software  for  any  purpose,  including  commercial
* applications, and to alter it and redistribute it freely, subject to the following restrictions:
*
*   1. The origin of this software must not be misrepresented; you must not claim that you  wrote the
*      original  software. If you use this  software  in a product, an  acknowledgment in the product
*      documentation would be appreciated but is not required.
*   2. Altered source versions must  be plainly  marked as such, and  must not be  misrepresented  as
*      being the original software.
*   3. This notice may not be removed or altered from any source distribution.
*/

#include "dinputto8.h"

HRESULT m_IDirectInputDeviceX::QueryInterface(REFIID riid, LPVOID FAR * ppvObj)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (ppvObj == nullptr)
	{
		return E_POINTER;
	}

	if (riid == IID_IUnknown ||
		riid == IID_IDirectInputDeviceW || riid == IID_IDirectInputDevice2W || riid == IID_IDirectInputDevice7W)
	{
		*ppvObj = static_cast<IDirectInputDevice7W*>(this);
	}
	else if (riid == IID_IDirectInputDeviceA || riid == IID_IDirectInputDevice2A || riid == IID_IDirectInputDevice7A)
	{
		*ppvObj = static_cast<IDirectInputDevice7A*>(this);
	}
	else
	{
		return ProxyInterface->QueryInterface(riid, ppvObj);
	}

	AddRef();
	return S_OK;
}

ULONG m_IDirectInputDeviceX::AddRef()
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return InterlockedIncrement(&RefCount);
}

ULONG m_IDirectInputDeviceX::Release()
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	ULONG ref = InterlockedDecrement(&RefCount);

	if (ref == 0)
	{
		delete this;
	}

	return ref;
}

// True when this device should be limited to the 32 buttons that DIJOYSTATE can
// represent. See the LegacyMaxButtons comment in the header for why.
//
// DIJOYSTATE2 first appears in the DirectX 7 SDK, so a caller asking for 0x0700 or
// later may legitimately be using c_dfDIJoystick2 and can address all 128 buttons.
// Only versions below that are clamped, which leaves DX7/DX8 callers untouched.
bool m_IDirectInputDeviceX::ClampLegacyButtons() const
{
	if (IsMouse || diVersion == 0 || diVersion >= 0x0700)
	{
		return false;
	}

	// DevType7 is already the DirectInput 1-7 style type, set by
	// InitializeEnumObjectData via ConvertDevTypeTo7 - compare it directly,
	// the same way that function does.
	return DevType7 == DIDEVTYPE_JOYSTICK;
}

HRESULT m_IDirectInputDeviceX::GetCapabilities(LPDIDEVCAPS lpDIDevCaps)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (!lpDIDevCaps || !lpDIDevCaps->dwSize)
	{
		return DIERR_INVALIDPARAM;
	}

	HRESULT hr = ProxyInterface->GetCapabilities(lpDIDevCaps);

	if (SUCCEEDED(hr))
	{
		DIDEVICEINSTANCEW didi = { sizeof(didi) };
		hr = GetDeviceInfo(&didi);
		if (SUCCEEDED(hr))
		{
			lpDIDevCaps->dwDevType = didi.dwDevType;
		}

		// Report only what a DIJOYSTATE-era caller can actually address. Reporting
		// 128 on a device the caller believes has at most 32 is what drives fixed
		// 32-entry lookup tables out of bounds.
		if (ClampLegacyButtons() && lpDIDevCaps->dwButtons > LegacyMaxButtons)
		{
			LOG_LIMIT(3, __FUNCTION__ << " Note: clamping reported buttons from "
				<< lpDIDevCaps->dwButtons << " to " << LegacyMaxButtons
				<< " for DirectInput version " << Logging::hex(diVersion));

			lpDIDevCaps->dwButtons = LegacyMaxButtons;
		}
	}

	return hr;
}

template HRESULT m_IDirectInputDeviceX::EnumObjectsX<IDirectInputDevice8A, LPDIENUMDEVICEOBJECTSCALLBACKA, DIDEVICEOBJECTINSTANCEA, DIDEVICEOBJECTINSTANCE_DX3A>(IDirectInputDevice8A*, LPDIENUMDEVICEOBJECTSCALLBACKA, LPVOID, DWORD);
template HRESULT m_IDirectInputDeviceX::EnumObjectsX<IDirectInputDevice8W, LPDIENUMDEVICEOBJECTSCALLBACKW, DIDEVICEOBJECTINSTANCEW, DIDEVICEOBJECTINSTANCE_DX3W>(IDirectInputDevice8W*, LPDIENUMDEVICEOBJECTSCALLBACKW, LPVOID, DWORD);
template <class T, class V, class D, class D_Old>
HRESULT m_IDirectInputDeviceX::EnumObjectsX(T* ProxyInterfaceT, V lpCallback, LPVOID pvRef, DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (!lpCallback)
	{
		return DIERR_INVALIDPARAM;
	}

	// EnumObjects of old DirectInput differs from DirectInput8 in three ways:
	// 1. When the data format is set, objects not specified in that format get an offset of -1 (all DInput versions).
	// 2. Objects are enumerated in order and with offsets that match a predefined data format, while DInput8 enumerates them in "raw data" order
	//    (all DInput versions except for 0x700 and 0x5B2).
	// 3. Collections are not enumerated, except for versions 0x5B2 and 0x700
	// Second element of the pair is the sorting order (used only if needed).
	using DeviceObjectList = std::list<std::pair<D, DWORD>>;

	// Callback structure
	struct ObjectEnumerator
	{
		DeviceObjectList objects;
		const EnumObjectDataMap* pObjectDataMap = nullptr;
		DWORD dwDefaultOffset = 0;
		V lpCallback = nullptr;
		LPVOID pvRef = nullptr;
		DWORD dwStructSize = sizeof(D);
		bool bOldDInputEnumerationBehaviour = false;
		bool bClampLegacyButtons = false;
		DWORD dwMaxButtons = LegacyMaxButtons;

		static BOOL CALLBACK StoreObjectsCallback(const D* lpddoi, LPVOID pvRef)
		{
			ObjectEnumerator* self = static_cast<ObjectEnumerator*>(pvRef);

			// Old DInput does not enumerate collections without data
			if (self->bOldDInputEnumerationBehaviour && DIDFT_GETTYPE(lpddoi->dwType) == (DIDFT_COLLECTION|DIDFT_NODATA))
			{
				return DIENUM_CONTINUE;
			}

			// Keep enumeration consistent with the button count reported by
			// GetCapabilities. Clamping one but not the other is worse than
			// clamping neither: a caller that trusts the count would still be
			// handed instance numbers beyond it here, and callers that size
			// their tables from the enumeration would still overflow.
			if (self->bClampLegacyButtons &&
				(DIDFT_GETTYPE(lpddoi->dwType) & DIDFT_BUTTON) != 0 &&
				DIDFT_GETINSTANCE(lpddoi->dwType) >= self->dwMaxButtons)
			{
				return DIENUM_CONTINUE;
			}

			auto& element = self->objects.emplace_back(*lpddoi, MAXDWORD);
			if (!self->pObjectDataMap->empty())
			{
				// For DInput versions that reorder elements, overwrite the offset unconditionally.
				// Otherwise, only overwrite it if it's -1 or not in the format at all.	
				auto it = FindByDITypeAndInstance(*self->pObjectDataMap, element.first.dwType);
				if (self->bOldDInputEnumerationBehaviour)
				{
					const ObjectOrderValue& objOrderValue = it != self->pObjectDataMap->end() ? it->second : ObjectOrderValue{self->dwDefaultOffset};
					element.first.dwOfs = objOrderValue.dwOfs;
					element.second = objOrderValue.dwSortOrder;
				}
				else
				{
					if (it != self->pObjectDataMap->end())
					{
						// If default offset is not 0, then it means we have set the data format
						if (self->dwDefaultOffset != 0)
						{
							element.first.dwOfs = it->second.dwOfs;
						}
					}
					else
					{
						element.first.dwOfs = self->dwDefaultOffset;
					}
				}
			}

			return DIENUM_CONTINUE;
		}

		static BOOL CALLBACK EnumObjectsCallback(const D* lpddoi, LPVOID pvRef)
		{
			const ObjectEnumerator* self = static_cast<ObjectEnumerator*>(pvRef);

			D DOI = {};
			CopyMemory(&DOI, lpddoi, min(lpddoi->dwSize, sizeof(D)));
			// Prevent DInput3 games from encountering a structure bigger than they might expect.
			DOI.dwSize = self->dwStructSize;

			return self->lpCallback(&DOI, self->pvRef);
		}

	} CallbackContext;
	CallbackContext.pvRef = pvRef;
	CallbackContext.lpCallback = lpCallback;
	CallbackContext.bOldDInputEnumerationBehaviour = diVersion < 0x700 && diVersion != 0x5B2;
	CallbackContext.pObjectDataMap = &EnumObjectDataLUT;
	CallbackContext.dwDefaultOffset = OffsetForMissingObjects;
	CallbackContext.dwStructSize = diVersion >= 0x500 ? sizeof(D) : sizeof(D_Old);
	CallbackContext.bClampLegacyButtons = ClampLegacyButtons();
	CallbackContext.dwMaxButtons = LegacyMaxButtons;

	HRESULT hr = ProxyInterfaceT->EnumObjects(ObjectEnumerator::StoreObjectsCallback, &CallbackContext, dwFlags);
	if (FAILED(hr))
	{
		return hr;
	}

	// Versions that aren't 0x5B2 and 0x700 need (stable) sorting by the sort order we prepared earlier
	if (diVersion < 0x700 && diVersion != 0x5B2)
	{
		CallbackContext.objects.sort([](const auto& left, const auto& right)
			{
				return left.second < right.second;
			});
	}

	for (const auto& object : CallbackContext.objects)
	{
		if (ObjectEnumerator::EnumObjectsCallback(&object.first, &CallbackContext) == DIENUM_STOP)
		{
			break;
		}
	}
	return DI_OK;
}

HRESULT m_IDirectInputDeviceX::GetProperty(REFGUID rguidProp, LPDIPROPHEADER pdiph)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterface->GetProperty(rguidProp, pdiph);
}

HRESULT m_IDirectInputDeviceX::SetProperty(REFGUID rguidProp, LPCDIPROPHEADER pdiph)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	// Get rguidProp as a raw integer value, assuming it's not an actual GUID pointer
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ") Property Identifier: " << reinterpret_cast<ULONG_PTR>(&rguidProp);

	return ProxyInterface->SetProperty(rguidProp, pdiph);
}

HRESULT m_IDirectInputDeviceX::Acquire()
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterface->Acquire();
}

HRESULT m_IDirectInputDeviceX::Unacquire()
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterface->Unacquire();
}

HRESULT m_IDirectInputDeviceX::GetDeviceState(DWORD cbData, LPVOID lpvData)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	// Handle data format offset
	if (Offset)
	{
		BYTE Data[MAX_KEYBOARD] = {};

		HRESULT hr = ProxyInterface->GetDeviceState(MAX_KEYBOARD, Data);

		if (SUCCEEDED(hr))
		{
			ZeroMemory(lpvData, cbData);

			if (Offset >= cbData)
			{
				Logging::Log() << __FUNCTION__ << " GetDeviceState: Offset exceeds buffer size! Offset=" << Offset << " cbData=" << cbData;
				return hr;
			}

			const DWORD copySize = min(MAX_KEYBOARD, cbData - Offset);
			memcpy((BYTE*)lpvData + Offset, Data, copySize);

		}

		return hr;
	}

	return ProxyInterface->GetDeviceState(cbData, lpvData);
}

HRESULT m_IDirectInputDeviceX::GetDeviceData(DWORD cbObjectData, LPDIDEVICEOBJECTDATA rgdod, LPDWORD pdwInOut, DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	//  If just peeking or clearing data
	if (dwFlags == DIGDD_PEEK || !rgdod || (pdwInOut && *pdwInOut == INFINITE))
	{
		return ProxyInterface->GetDeviceData(sizeof(DIDEVICEOBJECTDATA), rgdod, pdwInOut, dwFlags);
	}

	// Check for valid parameters
	if (!pdwInOut || !*pdwInOut || (cbObjectData != sizeof(DIDEVICEOBJECTDATA_DX3) && cbObjectData != sizeof(DIDEVICEOBJECTDATA)))
	{
		return DIERR_INVALIDPARAM;
	}

	EnterCriticalSection(&dics);

	// Check the size of the array
	if (*pdwInOut > pdod.size())
	{
		pdod.resize((*pdwInOut / 100 + 1) * 100);	// Increase buffer by factors of 100
	}

	HRESULT hr = ProxyInterface->GetDeviceData(sizeof(DIDEVICEOBJECTDATA), &pdod[0], pdwInOut, dwFlags);

	// Copy array
	if (SUCCEEDED(hr))
	{
		if (cbObjectData == sizeof(DIDEVICEOBJECTDATA_DX3))
		{
			CopyDeviceData((DIDEVICEOBJECTDATA_DX3*)rgdod, pdod.data(), *pdwInOut);
		}
		else
		{
			CopyDeviceData((DIDEVICEOBJECTDATA*)rgdod, pdod.data(), *pdwInOut);
		}
	}

	LeaveCriticalSection(&dics);

	return hr;
}

HRESULT m_IDirectInputDeviceX::SetDataFormat(LPCDIDATAFORMAT lpdf)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	// Check structure integrity
	if (!lpdf ||
		lpdf->dwSize != sizeof(DIDATAFORMAT) ||
		lpdf->dwObjSize != sizeof(DIOBJECTDATAFORMAT) ||
		lpdf->dwNumObjs > 2048 ||
		lpdf->dwDataSize > 8192)	// no device state should be larger
	{
		LOG_LIMIT(3, __FUNCTION__ << " Error: invalid DIDATAFORMAT detected: "
			<< " DevType7=" << DevType7
			<< " lpdf=" << lpdf
			<< " dwSize=" << (lpdf ? lpdf->dwSize : 0)
			<< " expectedSize=" << sizeof(DIDATAFORMAT)
			<< " dwObjSize=" << (lpdf ? lpdf->dwObjSize : 0)
			<< " expectedObjSize=" << sizeof(DIOBJECTDATAFORMAT)
			<< " rgodf=" << (lpdf ? lpdf->rgodf : nullptr)
			<< " dwNumObjs=" << (lpdf ? lpdf->dwNumObjs : 0)
			<< " dwDataSize=" << (lpdf ? lpdf->dwDataSize : 0)
		);

		return DIERR_INVALIDPARAM;
	}

	// Empty or missing object data
	if (!lpdf->rgodf || lpdf->dwNumObjs == 0 || lpdf->dwDataSize == 0)
	{
		if (HasValidFormat)
		{
			return ProxyInterface->SetDataFormat(&LastValidFormat);
		}

		LPCDIDATAFORMAT Format = nullptr;

		switch (DevType7)
		{
		case DIDEVTYPE_KEYBOARD:
			Format = &c_dfDIKeyboard;
			break;
		case DIDEVTYPE_MOUSE:
			Format =
				(lpdf->dwDataSize == c_dfDIMouse.dwDataSize) ? Format = &c_dfDIMouse :
				(lpdf->dwDataSize == c_dfDIMouse2.dwDataSize) ? Format = &c_dfDIMouse2 :
				(diVersion < 0x0700) ? &c_dfDIMouse : &c_dfDIMouse2;
			break;
		case DIDEVTYPE_JOYSTICK:
			Format =
				(lpdf->dwDataSize == c_dfDIJoystick.dwDataSize) ? Format = &c_dfDIJoystick :
				(lpdf->dwDataSize == c_dfDIJoystick2.dwDataSize) ? Format = &c_dfDIJoystick2 :
				(diVersion < 0x0700) ? &c_dfDIJoystick : &c_dfDIJoystick2;
			break;
		}

		if (!Format)
		{
			LOG_LIMIT(3, __FUNCTION__ << " Error: couldn't detect correct data format for device: "
				<< " DevType7=" << DevType7
				<< " lpdf=" << lpdf
				<< " dwSize=" << (lpdf ? lpdf->dwSize : 0)
				<< " expectedSize=" << sizeof(DIDATAFORMAT)
				<< " dwObjSize=" << (lpdf ? lpdf->dwObjSize : 0)
				<< " expectedObjSize=" << sizeof(DIOBJECTDATAFORMAT)
				<< " rgodf=" << (lpdf ? lpdf->rgodf : nullptr)
				<< " dwNumObjs=" << (lpdf ? lpdf->dwNumObjs : 0)
				<< " dwDataSize=" << (lpdf ? lpdf->dwDataSize : 0)
			);

			return DIERR_INVALIDPARAM;
		}

		Offset = 0;

		HRESULT hr = ProxyInterface->SetDataFormat(Format);
		if (SUCCEEDED(hr))
		{
			StoreLastValidFormat(Format);
			SetEnumObjectDataFromFormat(Format);
		}
		return hr;
	}

	// Handle data format offset
	if (lpdf->dwNumObjs < MAX_KEYBOARD && (lpdf->rgodf[0].dwType & DIDFT_BUTTON) && lpdf->rgodf[0].dwOfs != 0 && lpdf->rgodf[0].pguid && *lpdf->rgodf[0].pguid == GUID_Key)
	{
		Offset = lpdf->rgodf[0].dwOfs - 1;

		HRESULT hr = ProxyInterface->SetDataFormat(&c_dfDIKeyboard);
		if (SUCCEEDED(hr))
		{
			StoreLastValidFormat(&c_dfDIKeyboard);
			SetEnumObjectDataFromFormat(&c_dfDIKeyboard);
			return hr;
		}
	}

	rgodf.resize(lpdf->dwNumObjs);

	const DIDATAFORMAT df{
		sizeof(DIDATAFORMAT),
		sizeof(DIOBJECTDATAFORMAT),
		lpdf->dwFlags,
		lpdf->dwDataSize,
		lpdf->dwNumObjs,
		rgodf.data() };

	Logging::LogDebug() << __FUNCTION__ << " (" << this << ") "
		<< " Size: " << lpdf->dwSize
		<< " ObjSize: " << lpdf->dwObjSize
		<< " Flags: " << Logging::hex(lpdf->dwFlags)
		<< " DataSize: " << lpdf->dwDataSize
		<< " NumObjs: " << lpdf->dwNumObjs;

	// Fix unsupported flags
	for (DWORD x = 0; x < df.dwNumObjs; x++)
	{
		rgodf[x].pguid = lpdf->rgodf[x].pguid;
		rgodf[x].dwOfs = lpdf->rgodf[x].dwOfs;
		rgodf[x].dwType = ((lpdf->rgodf[x].dwType & DIDFT_ANYINSTANCE) == 0xFF00) ? lpdf->rgodf[x].dwType | DIDFT_ANYINSTANCE : lpdf->rgodf[x].dwType;
		rgodf[x].dwFlags = lpdf->rgodf[x].dwFlags;

		Logging::LogDebug() << __FUNCTION__ << " (" << this << ") -" << x << "-"
			<< " GUID: " << rgodf[x].pguid
			<< " Ofs: " << rgodf[x].dwOfs
			<< " Type: " << Logging::hex(rgodf[x].dwType)
			<< " Flags: " << Logging::hex(rgodf[x].dwFlags);
	}

	Offset = 0;

	HRESULT hr = ProxyInterface->SetDataFormat(&df);
	if (SUCCEEDED(hr))
	{
		StoreLastValidFormat(&df);
		SetEnumObjectDataFromFormat(&df);
	}
	return hr;
}

HRESULT m_IDirectInputDeviceX::SetEventNotification(HANDLE hEvent)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterface->SetEventNotification(hEvent);
}

HRESULT m_IDirectInputDeviceX::SetCooperativeLevel(HWND hwnd, DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ") hwnd: " << hwnd << " dwFlags: " << Logging::hex(dwFlags);

	// If hwnd is null, assign the main application window as a fallback
	if (!hwnd && IsMouse)
	{
		hwnd = GetMainWindow();
		Logging::LogDebug() << __FUNCTION__ << " Warning: null hwnd, using: " << hwnd << (dwFlags & DISCL_FOREGROUND ? " Removing: DISCL_FOREGROUND" : "");
		dwFlags = (dwFlags | DISCL_BACKGROUND) & ~DISCL_FOREGROUND;
	}

	return ProxyInterface->SetCooperativeLevel(hwnd, dwFlags);
}

template HRESULT m_IDirectInputDeviceX::GetObjectInfoX<IDirectInputDevice8A, LPDIDEVICEOBJECTINSTANCEA>(IDirectInputDevice8A*, LPDIDEVICEOBJECTINSTANCEA, DWORD, DWORD);
template HRESULT m_IDirectInputDeviceX::GetObjectInfoX<IDirectInputDevice8W, LPDIDEVICEOBJECTINSTANCEW>(IDirectInputDevice8W*, LPDIDEVICEOBJECTINSTANCEW, DWORD, DWORD);
template <class T, class V>
HRESULT m_IDirectInputDeviceX::GetObjectInfoX(T* ProxyInterfaceT, V pdidoi, DWORD dwObj, DWORD dwHow)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	HRESULT hr = ProxyInterfaceT->GetObjectInfo(pdidoi, dwObj, dwHow);

	if (SUCCEEDED(hr) && pdidoi && pdidoi->dwSize)
	{
		if (!EnumObjectDataLUT.empty())
		{
			const bool bOldDInputEnumerationBehaviour = diVersion < 0x700 && diVersion != 0x5B2;

			// For DInput versions that reorder elements, overwrite the offset unconditionally.
			// Otherwise, only overwrite it if it's -1 or not in the format at all.	
			auto it = FindByDITypeAndInstance(EnumObjectDataLUT, pdidoi->dwType);
			if (bOldDInputEnumerationBehaviour)
			{
				pdidoi->dwOfs = it != EnumObjectDataLUT.end() ? it->second.dwOfs : OffsetForMissingObjects;
			}
			else
			{
				if (it != EnumObjectDataLUT.end())
				{
					// If default offset is not 0, then it means we have set the data format
					if (OffsetForMissingObjects != 0)
					{
						pdidoi->dwOfs = it->second.dwOfs;
					}
				}
				else
				{
					pdidoi->dwOfs = OffsetForMissingObjects;
				}
			}
		}
	}

	return hr;
}

template HRESULT m_IDirectInputDeviceX::GetDeviceInfoX<IDirectInputDevice8A, LPDIDEVICEINSTANCEA>(IDirectInputDevice8A*, LPDIDEVICEINSTANCEA);
template HRESULT m_IDirectInputDeviceX::GetDeviceInfoX<IDirectInputDevice8W, LPDIDEVICEINSTANCEW>(IDirectInputDevice8W*, LPDIDEVICEINSTANCEW);
template <class T, class V>
HRESULT m_IDirectInputDeviceX::GetDeviceInfoX(T* ProxyInterfaceT, V pdidi)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (!pdidi || !pdidi->dwSize)
	{
		return DIERR_INVALIDPARAM;
	}

	HRESULT hr = ProxyInterfaceT->GetDeviceInfo(pdidi);

	if (SUCCEEDED(hr))
	{
		DWORD devType = GET_DIDEVICE_TYPE(pdidi->dwDevType);
		DWORD devSubType = GET_DIDEVICE_SUBTYPE(pdidi->dwDevType);
		DWORD hidDevice = pdidi->dwDevType & DIDEVTYPE_HID;
		BOOL IsGamepad = FALSE;
		DWORD devType7 = ConvertDevTypeTo7(devType, pdidi->wUsagePage, pdidi->wUsage, hidDevice, IsGamepad);
		DWORD devSubType7 = ConvertDevSubTypeTo7(devType, devType7, devSubType, IsGamepad);
		pdidi->dwDevType = devType7 | (devSubType7 << 8) | hidDevice;
	}

	return hr;
}

HRESULT m_IDirectInputDeviceX::RunControlPanel(HWND hwndOwner, DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterface->RunControlPanel(hwndOwner, dwFlags);
}

HRESULT m_IDirectInputDeviceX::Initialize(HINSTANCE hinst, DWORD dwVersion, REFGUID rguid)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	HRESULT hr = hresValidInstanceAndVersion(hinst, dwVersion);

	if (SUCCEEDED(hr))
	{
		hr = ProxyInterface->Initialize(hinst, 0x0800, rguid);

		if (SUCCEEDED(hr))
		{
			diVersion = dwVersion;
		}
	}

	return hr;
}

HRESULT m_IDirectInputDeviceX::CreateEffect(REFGUID rguid, LPCDIEFFECT lpeff, LPDIRECTINPUTEFFECT * ppdeff, LPUNKNOWN pUnkOuter)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ") Trying! " << rguid << " " << pUnkOuter;

	if (!ppdeff)
	{
		return DIERR_INVALIDPARAM;
	}
	*ppdeff = nullptr;

	if (pUnkOuter)
	{
		LOG_LIMIT(3, __FUNCTION__ << " Warning: 'pUnkOuter' is not null: " << pUnkOuter);
	}

	DIEFFECT eff = {};
	if (lpeff && lpeff->dwSize == sizeof(DIEFFECT_DX5))
	{
		memcpy(&eff, lpeff, lpeff->dwSize);
		eff.dwSize = sizeof(eff);
		lpeff = &eff;
	}

	IDirectInputEffect* ProxyEffect;
	HRESULT hr = ProxyInterface->CreateEffect(rguid, lpeff, &ProxyEffect, nullptr);

	if (hr == DIERR_INVALIDPARAM)
	{
		if (FixLegacyEffect(rguid, lpeff, eff))
		{
			hr = ProxyInterface->CreateEffect(rguid, lpeff, &ProxyEffect, nullptr);

			if (FAILED(hr))
			{
				Logging::Log() << __FUNCTION__ << " (" << this << ") Retry failed! hr: " << (DIERR)hr;
			}
			else
			{
				Logging::Log() << __FUNCTION__ << " (" << this << ") Successfully recovered from DIERR_INVALIDPARAM.";
			}
		}
	}

	if (SUCCEEDED(hr))
	{
		m_IDirectInputEffect* pEffect = new m_IDirectInputEffect(ProxyEffect);
		pEffect->SetVersion(diVersion);
		pEffect->SetGUID(rguid);

		*ppdeff = pEffect;
	}
	else
	{
		Logging::LogDebug() << __FUNCTION__ << " (" << this << ") Failed! hr: " << (DIERR)hr;

		m_IDirectInputEffect* pEffect = new m_IDirectInputEffect(nullptr);
		pEffect->SetVersion(diVersion);
		pEffect->SetGUID(rguid);

		// Return an effect class even on failure becasue some games don't check for failure
		*ppdeff = pEffect;
	}

	return hr;
}

template HRESULT m_IDirectInputDeviceX::EnumEffectsX<IDirectInputDevice8A, LPDIENUMEFFECTSCALLBACKA>(IDirectInputDevice8A*, LPDIENUMEFFECTSCALLBACKA, LPVOID, DWORD);
template HRESULT m_IDirectInputDeviceX::EnumEffectsX<IDirectInputDevice8W, LPDIENUMEFFECTSCALLBACKW>(IDirectInputDevice8W*, LPDIENUMEFFECTSCALLBACKW, LPVOID, DWORD);
template <class T, class V>
HRESULT m_IDirectInputDeviceX::EnumEffectsX(T* ProxyInterfaceT, V lpCallback, LPVOID pvRef, DWORD dwEffType)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterfaceT->EnumEffects(lpCallback, pvRef, dwEffType);
}

template HRESULT m_IDirectInputDeviceX::GetEffectInfoX<IDirectInputDevice8A, LPDIEFFECTINFOA>(IDirectInputDevice8A*, LPDIEFFECTINFOA, REFGUID);
template HRESULT m_IDirectInputDeviceX::GetEffectInfoX<IDirectInputDevice8W, LPDIEFFECTINFOW>(IDirectInputDevice8W*, LPDIEFFECTINFOW, REFGUID);
template <class T, class V>
HRESULT m_IDirectInputDeviceX::GetEffectInfoX(T* ProxyInterfaceT, V pdei, REFGUID rguid)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterfaceT->GetEffectInfo(pdei, rguid);
}

HRESULT m_IDirectInputDeviceX::GetForceFeedbackState(LPDWORD pdwOut)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterface->GetForceFeedbackState(pdwOut);
}

HRESULT m_IDirectInputDeviceX::SendForceFeedbackCommand(DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterface->SendForceFeedbackCommand(dwFlags);
}

HRESULT m_IDirectInputDeviceX::EnumCreatedEffectObjects(LPDIENUMCREATEDEFFECTOBJECTSCALLBACK lpCallback, LPVOID pvRef, DWORD fl)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (!lpCallback)
	{
		return DIERR_INVALIDPARAM;
	}

	// Callback structure
	struct EffectEnumerator
	{
		LPDIENUMCREATEDEFFECTOBJECTSCALLBACK lpCallback = nullptr;
		LPVOID pvRef = nullptr;

		static BOOL CALLBACK EnumEffectCallback(LPDIRECTINPUTEFFECT pdeff, LPVOID pvRef)
		{
			EffectEnumerator* self = static_cast<EffectEnumerator*>(pvRef);

			if (pdeff)
			{
				m_IDirectInputEffect* WrapperEffect = ProxyAddressLookupTable.FindAddress<m_IDirectInputEffect>(pdeff);
				if (WrapperEffect == nullptr)
				{
					WrapperEffect = new m_IDirectInputEffect(pdeff);
				}
				pdeff = WrapperEffect;
			}

			return self->lpCallback(pdeff, self->pvRef);
		}
	} CallbackContext;
	CallbackContext.pvRef = pvRef;
	CallbackContext.lpCallback = lpCallback;

	return ProxyInterface->EnumCreatedEffectObjects(EffectEnumerator::EnumEffectCallback, &CallbackContext, fl);
}

HRESULT m_IDirectInputDeviceX::Escape(LPDIEFFESCAPE pesc)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterface->Escape(pesc);
}

HRESULT m_IDirectInputDeviceX::Poll()
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	HRESULT hr = ProxyInterface->Poll();

	return (hr == DI_NOEFFECT) ? DI_OK : hr;
}

HRESULT m_IDirectInputDeviceX::SendDeviceData(DWORD cbObjectData, LPCDIDEVICEOBJECTDATA rgdod, LPDWORD pdwInOut, DWORD fl)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (!pdwInOut || !rgdod || (cbObjectData != sizeof(DIDEVICEOBJECTDATA_DX3) && cbObjectData != sizeof(DIDEVICEOBJECTDATA)))
	{
		return DIERR_INVALIDPARAM;
	}

	EnterCriticalSection(&dics);

	// Check the size of the array
	if (*pdwInOut > pdod.size())
	{
		pdod.resize((*pdwInOut / 100 + 1) * 100);	// Increase buffer by factors of 100
	}

	// Copy array
	if (cbObjectData == sizeof(DIDEVICEOBJECTDATA_DX3))
	{
		CopyDeviceData(pdod.data(), (DIDEVICEOBJECTDATA_DX3*)rgdod, *pdwInOut);
	}
	else
	{
		CopyDeviceData(pdod.data(), (DIDEVICEOBJECTDATA*)rgdod, *pdwInOut);
	}

	HRESULT hr = ProxyInterface->SendDeviceData(sizeof(DIDEVICEOBJECTDATA), &pdod[0], pdwInOut, fl);

	LeaveCriticalSection(&dics);

	return hr;
}

template HRESULT m_IDirectInputDeviceX::EnumEffectsInFileX<IDirectInputDevice8A, LPCSTR>(IDirectInputDevice8A*, LPCSTR, LPDIENUMEFFECTSINFILECALLBACK, LPVOID, DWORD);
template HRESULT m_IDirectInputDeviceX::EnumEffectsInFileX<IDirectInputDevice8W, LPCWSTR>(IDirectInputDevice8W*, LPCWSTR, LPDIENUMEFFECTSINFILECALLBACK, LPVOID, DWORD);
template <class T, class V>
HRESULT m_IDirectInputDeviceX::EnumEffectsInFileX(T* ProxyInterfaceT, V lpszFileName, LPDIENUMEFFECTSINFILECALLBACK pec, LPVOID pvRef, DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterfaceT->EnumEffectsInFile(lpszFileName, pec, pvRef, dwFlags);
}

template HRESULT m_IDirectInputDeviceX::WriteEffectToFileX<IDirectInputDevice8A, LPCSTR>(IDirectInputDevice8A*, LPCSTR, DWORD, LPDIFILEEFFECT, DWORD);
template HRESULT m_IDirectInputDeviceX::WriteEffectToFileX<IDirectInputDevice8W, LPCWSTR>(IDirectInputDevice8W*, LPCWSTR, DWORD, LPDIFILEEFFECT, DWORD);
template <class T, class V>
HRESULT m_IDirectInputDeviceX::WriteEffectToFileX(T* ProxyInterfaceT, V lpszFileName, DWORD dwEntries, LPDIFILEEFFECT rgDiFileEft, DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	return ProxyInterfaceT->WriteEffectToFile(lpszFileName, dwEntries, rgDiFileEft, dwFlags);
}

// ******************************
// Helper functions
// ******************************

HWND m_IDirectInputDeviceX::GetMainWindow()
{
	struct ENUMEDATA
	{
		DWORD processId = GetCurrentProcessId();
		HWND mainWindow = nullptr;
	} WindowData;

	EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL
	{
		DWORD wndProcessId;
		GetWindowThreadProcessId(hwnd, &wndProcessId);
		ENUMEDATA* WindowData = reinterpret_cast<ENUMEDATA*>(lParam);

		if (wndProcessId == WindowData->processId && GetWindow(hwnd, GW_OWNER) == nullptr && IsWindowVisible(hwnd))
		{
			WindowData->mainWindow = hwnd;
			return FALSE;  // Stop enumerating once found
		}

		return TRUE;
	}, reinterpret_cast<LPARAM>(&WindowData));

	// Fallback to GetForegroundWindow if no suitable window is found
	if (!WindowData.mainWindow)
	{
		WindowData.mainWindow = GetForegroundWindow();
	}

	return WindowData.mainWindow;
}

// Our EnumObjectDataLUT contains only abstract types AXIS, BUTTON and POV, so consider it a match if
// any bit of the type matches (e.g. DIDFT_AXIS is 3 while DIDFT_ABSAXIS is 1).
template<typename T>
static auto m_IDirectInputDeviceX::FindByDITypeAndInstance(T& collection, DWORD dwType)
{
	auto it = collection.lower_bound(dwType & 0xFFFFFF);
	if (it != collection.end())
	{
		if (!(DIDFT_GETINSTANCE(it->first) == DIDFT_GETINSTANCE(dwType) &&
			(DIDFT_GETTYPE(dwType) == 0 || (DIDFT_GETTYPE(dwType) & DIDFT_GETTYPE(it->first)) != 0)))
		{
			it = collection.end();
		}
	}
	return it;
}

void m_IDirectInputDeviceX::InitializeEnumObjectData()
{
	DWORD dwDevType;
	WORD wUsagePage;
	WORD wUsage;

	if (DeviceIID == IID_IDirectInputDevice8W)
	{
		DIDEVICEINSTANCEW didi{ sizeof(didi) };
		if (FAILED(ProxyInterfaceW->GetDeviceInfo(&didi)))
		{
			Logging::Log() << __FUNCTION__ << " Warning: Failed to get GetDeviceInfo()!";
			return;
		}
		dwDevType = didi.dwDevType;
		wUsagePage = didi.wUsagePage;
		wUsage = didi.wUsage;
	}
	else
	{
		DIDEVICEINSTANCEA didi{ sizeof(didi) };
		if (FAILED(ProxyInterfaceA->GetDeviceInfo(&didi)))
		{
			Logging::Log() << __FUNCTION__ << " Warning: Failed to get GetDeviceInfo()!";
			return;
		}
		dwDevType = didi.dwDevType;
		wUsagePage = didi.wUsagePage;
		wUsage = didi.wUsage;
	}

	BOOL IsGamepad = FALSE;
	DevType7 = ConvertDevTypeTo7(GET_DIDEVICE_TYPE(dwDevType), wUsagePage, wUsage, dwDevType & DIDEVTYPE_HID, IsGamepad);

	// We only need to do this trickery for game controllers - keyboard/mice should be sorted fine
	// If this is ever proven to be false, just add code here for other DIDEVTYPE_*
	if (DevType7 == DIDEVTYPE_JOYSTICK)
	{
		// List based off the one in Wine, and restructured to match our use case better:
		// https://gitlab.winehq.org/besentv/wine/-/blob/wine-1.5.29/dlls/dinput/data_formats.c#L82
		// The important part is to keep instances of the same object type (axis, POV, button etc.) in order.
		auto AddObject = [this](DWORD key, DWORD dwOfs)
		{
			EnumObjectDataLUT.try_emplace(key, ObjectOrderValue{ dwOfs, dwOfs });
		};

		// Axes
		{
			DWORD dwAxisInstanceNo = 0;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), DIJOFS_X); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), DIJOFS_Y); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), DIJOFS_Z); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), DIJOFS_RX); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), DIJOFS_RY); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), DIJOFS_RZ); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), DIJOFS_SLIDER(0)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), DIJOFS_SLIDER(1)); dwAxisInstanceNo++;

			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lVX)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lVY)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lVZ)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lVRx)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lVRy)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lVRz)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, rglVSlider[0])); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, rglVSlider[1])); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lAX)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lAY)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lAZ)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lARx)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lARy)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lARz)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, rglASlider[0])); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, rglASlider[1])); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lFX)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lFY)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lFZ)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lFRx)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lFRy)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, lFRz)); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, rglFSlider[0])); dwAxisInstanceNo++;
			AddObject(DIDFT_AXIS | DIDFT_MAKEINSTANCE(dwAxisInstanceNo), FIELD_OFFSET(DIJOYSTATE2, rglFSlider[1])); dwAxisInstanceNo++;
		}

		// POV
		for (DWORD dwPovNo = 0; dwPovNo < 4; ++dwPovNo)
		{
			AddObject(DIDFT_POV | DIDFT_MAKEINSTANCE(dwPovNo), DIJOFS_POV(dwPovNo));
		}

		// Buttons
		for (DWORD dwButtonNo = 0; dwButtonNo < 128; ++dwButtonNo)
		{
			AddObject(DIDFT_BUTTON | DIDFT_MAKEINSTANCE(dwButtonNo), DIJOFS_BUTTON(dwButtonNo));
		}
	}
}

void m_IDirectInputDeviceX::StoreLastValidFormat(LPCDIDATAFORMAT lpdf)
{
	if (!lpdf)
	{
		return;
	}

	// Copy object array safely
	if (lpdf->dwNumObjs && lpdf->rgodf)
	{
		LastValidObjects.assign(lpdf->rgodf, lpdf->rgodf + lpdf->dwNumObjs);
	}
	else
	{
		LastValidObjects.clear();
	}

	// Copy the structure
	LastValidFormat = *lpdf;

	// Redirect pointer to our owned memory
	LastValidFormat.rgodf = LastValidObjects.empty() ? nullptr : LastValidObjects.data();

	HasValidFormat = true;
}

void m_IDirectInputDeviceX::SetEnumObjectDataFromFormat(LPCDIDATAFORMAT lpdf)
{
	OffsetForMissingObjects = static_cast<DWORD>(-1);

	// First set all offsets to -1, then update them for any objects that are defined
	for (auto& element : EnumObjectDataLUT)
	{
		element.second.dwOfs = static_cast<DWORD>(-1);
	}

	// lpdf is most likely going to contain mostly DIDFT_ANYINSTANCE as instance numbers,
	// so we need a map to track those by type.
	// Mixing specific instances and DIDFT_ANYINSTANCE for the same type is not permitted,
	// so we don't need to worry about aliasing.
	std::map<DWORD, DWORD> InstanceNumbersByType{
		{ DIDFT_AXIS, 0 }, { DIDFT_BUTTON, 0 }, { DIDFT_POV, 0 },
	};

	// To support proper relocation of axes with specific GUIDs, we need to "remember" their respective instance numbers.
	// Annoying, but at least it can be contained into just this function.
	std::list<std::pair<const GUID*, DWORD>> InstanceNumbersByGUID;
	if (DevType7 == DIDEVTYPE_MOUSE)
	{
		DWORD instanceNo = 0;
		InstanceNumbersByGUID.emplace_back(&GUID_XAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_YAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_ZAxis, instanceNo++);
	}
	else if (DevType7 == DIDEVTYPE_JOYSTICK)
	{
		DWORD instanceNo = 0;
		InstanceNumbersByGUID.emplace_back(&GUID_XAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_YAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_ZAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RxAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RyAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RzAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_Slider, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_Slider, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_XAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_YAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_ZAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RxAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RyAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RzAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_Slider, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_Slider, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_XAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_YAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_ZAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RxAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RyAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RzAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_Slider, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_Slider, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_XAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_YAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_ZAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RxAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RyAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_RzAxis, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_Slider, instanceNo++);
		InstanceNumbersByGUID.emplace_back(&GUID_Slider, instanceNo++);
	}

	const auto begin = lpdf->rgodf;
	const auto end = begin + lpdf->dwNumObjs;
	for (auto it = begin; it != end; ++it)
	{
		auto instanceNumIt = FindByDITypeAndInstance(InstanceNumbersByType, DIDFT_GETTYPE(it->dwType));
		if (instanceNumIt != InstanceNumbersByType.end())
		{
			DWORD instanceNum = DIDFT_GETINSTANCE(it->dwType);
			if (instanceNum == 0xFFFF) // Is ANYINSTANCE in use?
			{
				// Does this GUID have a predefined instance?
				auto instanceGuidIt = std::find_if(InstanceNumbersByGUID.begin(), InstanceNumbersByGUID.end(),
					[pguid = it->pguid](const auto& e)
				{
					const GUID& a = pguid ? *pguid : GUID{};
					const GUID& b = e.first ? *e.first : GUID{};
					return memcmp(&a, &b, sizeof(GUID)) == 0;
				});
				if (instanceGuidIt != InstanceNumbersByGUID.end())
				{
					instanceNum = instanceGuidIt->second;
					// Once a GUID has been used, "pop" it so the next object with the same GUID is used next time
					InstanceNumbersByGUID.erase(instanceGuidIt);
				}
				else
				{
					instanceNum = instanceNumIt->second++;
				}
			}

			auto enumObjectIt = FindByDITypeAndInstance(EnumObjectDataLUT, DIDFT_MAKEINSTANCE(instanceNum) | DIDFT_GETTYPE(it->dwType));
			if (enumObjectIt != EnumObjectDataLUT.end())
			{
				enumObjectIt->second.dwOfs = it->dwOfs;
			}
		}
	}
}
