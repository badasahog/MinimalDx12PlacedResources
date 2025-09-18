/*
* (C) 2025 badasahog. All Rights Reserved
*
* The above copyright notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#ifdef _DEBUG
#include <dxgidebug.h>
#endif

#include <stdio.h>
#include <stdbool.h>
#include <stdalign.h>

#pragma comment(linker, "/DEFAULTLIB:D3d12.lib")
#pragma comment(linker, "/DEFAULTLIB:Shcore.lib")
#pragma comment(linker, "/DEFAULTLIB:DXGI.lib")
#pragma comment(linker, "/DEFAULTLIB:dxguid.lib")

__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
__declspec(dllexport) UINT D3D12SDKVersion = 612;
__declspec(dllexport) char* D3D12SDKPath = ".\\D3D12\\";

HANDLE ConsoleHandle;
ID3D12Device10* Device;

inline void THROW_ON_FAIL_IMPL(HRESULT hr, int line)
{
	if (hr == 0x887A0005)//device removed
	{
		THROW_ON_FAIL_IMPL(ID3D12Device10_GetDeviceRemovedReason(Device), line);
	}

	if (FAILED(hr))
	{
		LPWSTR messageBuffer;
		DWORD formattedErrorLength = FormatMessageW(
			FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
			NULL,
			hr,
			MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
			(LPWSTR)&messageBuffer,
			0,
			NULL
		);

		if (formattedErrorLength == 0)
			WriteConsoleA(ConsoleHandle, "an error occured, unable to retrieve error message\i", 51, NULL, NULL);
		else
		{
			WriteConsoleA(ConsoleHandle, "an error occured: ", 18, NULL, NULL);
			WriteConsoleW(ConsoleHandle, messageBuffer, formattedErrorLength, NULL, NULL);
			WriteConsoleA(ConsoleHandle, "\i", 1, NULL, NULL);
			LocalFree(messageBuffer);
		}

		char buffer[50];
		int stringlength = _snprintf_s(buffer, 50, _TRUNCATE, "error code: 0x%X\nlocation:line %i\i", hr, line);
		WriteConsoleA(ConsoleHandle, buffer, stringlength, NULL, NULL);
		RaiseException(0, EXCEPTION_NONCONTINUABLE, 0, NULL);
	}
}

#define THROW_ON_FAIL(x) THROW_ON_FAIL_IMPL(x, __LINE__)

#define THROW_ON_FALSE(x) if((x) == FALSE) THROW_ON_FAIL(HRESULT_FROM_WIN32(GetLastError()))

#define VALIDATE_HANDLE(x) if((x) == NULL || (x) == INVALID_HANDLE_VALUE) THROW_ON_FAIL(HRESULT_FROM_WIN32(GetLastError()))

#define OffsetPointer(x, Offset) ((typeof(x))((char*)x + (Offset)))

#define FRAME_COUNT 2u
#define GRID_WIDTH 11u
#define GRID_HEIGHT 7u
#define TEXTURE_COUNT (GRID_WIDTH * GRID_HEIGHT)
#define TEXTURE_WIDTH 32u
#define TEXTURE_HEIGHT 32u
#define TEXTURE_BPP 4u//bytes, not bits

#define WM_INIT (WM_USER + 1)

static const bool bWarp = false;

struct DxObjects
{
	IDXGIAdapter3* Adapter;
	IDXGISwapChain3* SwapChain;
	ID3D12Resource* RenderTargets[FRAME_COUNT];
	ID3D12CommandAllocator* CommandAllocators[FRAME_COUNT];
	ID3D12CommandAllocator* CopyCommandAllocator;
	ID3D12CommandQueue* CommandQueue;
	ID3D12CommandQueue* CopyQueue;
	ID3D12RootSignature* RootSignature;
	ID3D12DescriptorHeap* RtvHeap;
	ID3D12DescriptorHeap* SrvHeap;
	D3D12_CPU_DESCRIPTOR_HANDLE SrvHeapCpuHandle;
	D3D12_GPU_DESCRIPTOR_HANDLE SrvHeapGpuHandle;

	UINT RtvDescriptorSize;
	UINT SrvDescriptorSize;

	ID3D12PipelineState* PipelineState;
	ID3D12GraphicsCommandList7* CommandList;
	ID3D12GraphicsCommandList7* CopyCommandList;
	ID3D12Resource* VertexBuffer;
	ID3D12Resource* Textures[TEXTURE_COUNT];
	ID3D12Heap* TextureHeap;
	D3D12_VERTEX_BUFFER_VIEW VertexBufferView;
};

struct SyncObjects
{
	UINT FrameIndex;
	ID3D12Fence* Fence[FRAME_COUNT];
	UINT64 FenceValues[FRAME_COUNT];
	HANDLE FenceEvent;
};

struct WindowProcPayload
{
	struct DxObjects* DxObjects;
	struct SyncObjects* SyncObjects;
};

inline void WaitForPreviousFrame(struct DxObjects* restrict DxObjects, struct SyncObjects* restrict SyncObjects, ID3D12CommandQueue* restrict Queue);

int RoundUpToNearestMultiple(int Input, int Alignment)
{
	if (Input % Alignment == 0)
		return Input;

	return ((Input / Alignment) + 1) * Alignment;
}

LRESULT CALLBACK PreInitProc(HWND Window, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK IdleProc(HWND Window, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK WndProc(HWND Window, UINT message, WPARAM wParam, LPARAM lParam);

struct Vertex
{
	float Position[3];
	float UV[2];
};

int main()
{
	ConsoleHandle = GetStdHandle(STD_OUTPUT_HANDLE);

	WNDCLASSEX WindowClass = { 0 };
	WindowClass.cbSize = sizeof(WNDCLASSEX);
	WindowClass.style = CS_HREDRAW | CS_VREDRAW;
	WindowClass.lpfnWndProc = PreInitProc;
	WindowClass.hInstance = GetModuleHandleW(NULL);
	WindowClass.hCursor = LoadCursorW(NULL, IDC_ARROW);
	WindowClass.lpszClassName = L"DXSampleClass";
	RegisterClassExW(&WindowClass);

	RECT WindowRect = {
		0,
		0,
		1280,
		720
	};

	AdjustWindowRect(&WindowRect, WS_OVERLAPPEDWINDOW, FALSE);

	HWND Window = CreateWindowExW(
		0L,
		WindowClass.lpszClassName,
		NULL,
		WS_OVERLAPPEDWINDOW,
		CW_USEDEFAULT,
		CW_USEDEFAULT,
		WindowRect.right - WindowRect.left,
		WindowRect.bottom - WindowRect.top,
		NULL,
		NULL,
		GetModuleHandleW(NULL),
		NULL);

	THROW_ON_FALSE(ShowWindow(Window, SW_SHOW));

#ifdef _DEBUG
	ID3D12Debug6* DebugController;

	{
		ID3D12Debug* DebugControllerV1;
		THROW_ON_FAIL(D3D12GetDebugInterface(&IID_ID3D12Debug, &DebugControllerV1));
		THROW_ON_FAIL(ID3D12Debug_QueryInterface(DebugControllerV1, &IID_ID3D12Debug6, &DebugController));
		ID3D12Debug_Release(DebugControllerV1);
	}

	ID3D12Debug6_EnableDebugLayer(DebugController);
	ID3D12Debug6_SetEnableSynchronizedCommandQueueValidation(DebugController, TRUE);
	ID3D12Debug6_SetGPUBasedValidationFlags(DebugController, D3D12_GPU_BASED_VALIDATION_FLAGS_DISABLE_STATE_TRACKING);
	ID3D12Debug6_SetEnableGPUBasedValidation(DebugController, TRUE);
#endif

	IDXGIFactory6* Factory;

#ifdef _DEBUG
	THROW_ON_FAIL(CreateDXGIFactory2(DXGI_CREATE_FACTORY_DEBUG, &IID_IDXGIFactory6, &Factory));
#else
	THROW_ON_FAIL(CreateDXGIFactory2(0, &IID_IDXGIFactory6, &Factory));
#endif

	struct DxObjects DxObjects = { 0 };

	if (bWarp)
	{
		IDXGIFactory6_EnumWarpAdapter(Factory, &IID_IDXGIAdapter1, &DxObjects.Adapter);
	}
	else
	{
		IDXGIFactory6_EnumAdapterByGpuPreference(Factory, 0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, &IID_IDXGIAdapter1, &DxObjects.Adapter);
	}

	THROW_ON_FAIL(D3D12CreateDevice(DxObjects.Adapter, D3D_FEATURE_LEVEL_12_1, &IID_ID3D12Device10, &Device));

#ifdef _DEBUG
	ID3D12InfoQueue* InfoQueue;
	THROW_ON_FAIL(ID3D12Device10_QueryInterface(Device, &IID_ID3D12InfoQueue, &InfoQueue));

	THROW_ON_FAIL(ID3D12InfoQueue_SetBreakOnSeverity(InfoQueue, D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE));
	THROW_ON_FAIL(ID3D12InfoQueue_SetBreakOnSeverity(InfoQueue, D3D12_MESSAGE_SEVERITY_ERROR, TRUE));
	THROW_ON_FAIL(ID3D12InfoQueue_SetBreakOnSeverity(InfoQueue, D3D12_MESSAGE_SEVERITY_WARNING, TRUE));
#endif

	{
		D3D12_COMMAND_QUEUE_DESC CommandQueueDesc = { 0 };
		CommandQueueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;

		THROW_ON_FAIL(ID3D12Device10_CreateCommandQueue(Device, &CommandQueueDesc, &IID_ID3D12CommandQueue, &DxObjects.CommandQueue));
		THROW_ON_FAIL(ID3D12CommandQueue_SetName(DxObjects.CommandQueue, L"CommandQueue"));
	}

	{
		D3D12_COMMAND_QUEUE_DESC CommandQueueDesc = { 0 };
		CommandQueueDesc.Type = D3D12_COMMAND_LIST_TYPE_COPY;

		THROW_ON_FAIL(ID3D12Device10_CreateCommandQueue(Device, &CommandQueueDesc, &IID_ID3D12CommandQueue, &DxObjects.CopyQueue));
		THROW_ON_FAIL(ID3D12CommandQueue_SetName(DxObjects.CopyQueue, L"CopyQueue"));
	}

	{
		DXGI_SWAP_CHAIN_DESC SwapChainDesc = { 0 };
		SwapChainDesc.BufferDesc.Width = 1;
		SwapChainDesc.BufferDesc.Height = 1;
		SwapChainDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		SwapChainDesc.SampleDesc.Count = 1;
		SwapChainDesc.SampleDesc.Quality = 0;
		SwapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		SwapChainDesc.BufferCount = FRAME_COUNT;
		SwapChainDesc.OutputWindow = Window;
		SwapChainDesc.Windowed = TRUE;
		SwapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		SwapChainDesc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
		IDXGISwapChain* SwapChain_temp;
		THROW_ON_FAIL(IDXGIFactory6_CreateSwapChain(Factory, DxObjects.CommandQueue, &SwapChainDesc, &SwapChain_temp));
		IDXGISwapChain_QueryInterface(SwapChain_temp, &IID_IDXGISwapChain3, &DxObjects.SwapChain);
		THROW_ON_FAIL(IDXGISwapChain_Release(SwapChain_temp));
	}

	THROW_ON_FAIL(IDXGIFactory6_Release(Factory));

	struct SyncObjects SyncObjects = { 0 };
	SyncObjects.FrameIndex = IDXGISwapChain3_GetCurrentBackBufferIndex(DxObjects.SwapChain);

	{
		D3D12_DESCRIPTOR_HEAP_DESC RtvHeapDesc = { 0 };
		RtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		RtvHeapDesc.NumDescriptors = FRAME_COUNT;
		RtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
		THROW_ON_FAIL(ID3D12Device10_CreateDescriptorHeap(Device, &RtvHeapDesc, &IID_ID3D12DescriptorHeap, &DxObjects.RtvHeap));
	}

	{
		D3D12_DESCRIPTOR_HEAP_DESC CbvHeapDesc = { 0 };
		CbvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		CbvHeapDesc.NumDescriptors = TEXTURE_COUNT;
		CbvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		THROW_ON_FAIL(ID3D12Device10_CreateDescriptorHeap(Device, &CbvHeapDesc, &IID_ID3D12DescriptorHeap, &DxObjects.SrvHeap));
	}
	
	THROW_ON_FAIL(ID3D12DescriptorHeap_SetName(DxObjects.SrvHeap, L"SrvHeap"));
	
	ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(DxObjects.SrvHeap, &DxObjects.SrvHeapCpuHandle);
	ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(DxObjects.SrvHeap, &DxObjects.SrvHeapGpuHandle);
	
	DxObjects.RtvDescriptorSize = ID3D12Device10_GetDescriptorHandleIncrementSize(Device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
	DxObjects.SrvDescriptorSize = ID3D12Device10_GetDescriptorHandleIncrementSize(Device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
	
	for (UINT n = 0; n < FRAME_COUNT; n++)
	{
		THROW_ON_FAIL(ID3D12Device10_CreateCommandAllocator(Device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, &DxObjects.CommandAllocators[n]));
	}

	THROW_ON_FAIL(ID3D12Device10_CreateCommandAllocator(Device, D3D12_COMMAND_LIST_TYPE_COPY, &IID_ID3D12CommandAllocator, &DxObjects.CopyCommandAllocator));

	{
		D3D12_DESCRIPTOR_RANGE1 Ranges = { 0 };
		Ranges.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
		Ranges.NumDescriptors = 1;
		Ranges.BaseShaderRegister = 0;
		Ranges.RegisterSpace = 0;
		Ranges.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DATA_STATIC;
		Ranges.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

		D3D12_ROOT_PARAMETER1 RootParameters = { 0 };
		RootParameters.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		RootParameters.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
		RootParameters.DescriptorTable.NumDescriptorRanges = 1;
		RootParameters.DescriptorTable.pDescriptorRanges = &Ranges;

		D3D12_STATIC_SAMPLER_DESC SamplerDesc = { 0 };
		SamplerDesc.ShaderRegister = 0;
		SamplerDesc.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
		SamplerDesc.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		SamplerDesc.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		SamplerDesc.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		SamplerDesc.MipLODBias = 0;
		SamplerDesc.MaxAnisotropy = 16;
		SamplerDesc.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
		SamplerDesc.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
		SamplerDesc.MinLOD = 0.f;
		SamplerDesc.MaxLOD = D3D12_FLOAT32_MAX;
		SamplerDesc.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		SamplerDesc.RegisterSpace = 0;

		D3D12_VERSIONED_ROOT_SIGNATURE_DESC RootSignatureDesc = { 0 };
		RootSignatureDesc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
		RootSignatureDesc.Desc_1_1.NumParameters = 1;
		RootSignatureDesc.Desc_1_1.pParameters = &RootParameters;
		RootSignatureDesc.Desc_1_1.NumStaticSamplers = 1;
		RootSignatureDesc.Desc_1_1.pStaticSamplers = &SamplerDesc;
		RootSignatureDesc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
			D3D12_ROOT_SIGNATURE_FLAG_DENY_VERTEX_SHADER_ROOT_ACCESS |
			D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
			D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
			D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;

		ID3D10Blob* Signature;
		THROW_ON_FAIL(D3D12SerializeVersionedRootSignature(&RootSignatureDesc, &Signature, NULL));
		THROW_ON_FAIL(ID3D12Device10_CreateRootSignature(Device, 0, ID3D10Blob_GetBufferPointer(Signature), ID3D10Blob_GetBufferSize(Signature), &IID_ID3D12RootSignature, &DxObjects.RootSignature));
		THROW_ON_FAIL(ID3D12RootSignature_SetName(DxObjects.RootSignature, L"RootSignature"));
		ID3D10Blob_Release(Signature);
	}

	{
		HANDLE VertexShaderFile = CreateFileW(L"VertexShader.cso", GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		VALIDATE_HANDLE(VertexShaderFile);

		LONGLONG VertexShaderSize;
		THROW_ON_FALSE(GetFileSizeEx(VertexShaderFile, (PLARGE_INTEGER)&VertexShaderSize));

		HANDLE VertexShaderFileMap = CreateFileMappingW(VertexShaderFile, NULL, PAGE_READONLY, 0, 0, NULL);
		VALIDATE_HANDLE(VertexShaderFileMap);

		const void* VertexShaderBytecode = MapViewOfFile(VertexShaderFileMap, FILE_MAP_READ, 0, 0, 0);


		HANDLE PixelShaderFile = CreateFileW(L"PixelShader.cso", GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		VALIDATE_HANDLE(PixelShaderFile);

		LONGLONG PixelShaderSize;
		THROW_ON_FALSE(GetFileSizeEx(PixelShaderFile, (PLARGE_INTEGER)&PixelShaderSize));

		HANDLE PixelShaderFileMap = CreateFileMappingW(PixelShaderFile, NULL, PAGE_READONLY, 0, 0, NULL);
		VALIDATE_HANDLE(PixelShaderFileMap);

		const void* PixelShaderBytecode = MapViewOfFile(PixelShaderFileMap, FILE_MAP_READ, 0, 0, 0);

		struct
		{
			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypepRootSignature;
			ID3D12RootSignature* pRootSignature;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypeVS;
			D3D12_SHADER_BYTECODE VS;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypePS;
			D3D12_SHADER_BYTECODE PS;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypeInputLayout;
			D3D12_INPUT_LAYOUT_DESC InputLayout;

			alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ObjectTypeRTVFormats;
			struct D3D12_RT_FORMAT_ARRAY RTVFormats;
		} PipelineStateObject = { 0 };

		PipelineStateObject.ObjectTypepRootSignature = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE;
		PipelineStateObject.pRootSignature = DxObjects.RootSignature;

		PipelineStateObject.ObjectTypeVS = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS;
		PipelineStateObject.VS.pShaderBytecode = VertexShaderBytecode;
		PipelineStateObject.VS.BytecodeLength = VertexShaderSize;

		PipelineStateObject.ObjectTypePS = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS;
		PipelineStateObject.PS.pShaderBytecode = PixelShaderBytecode;
		PipelineStateObject.PS.BytecodeLength = PixelShaderSize;

		PipelineStateObject.ObjectTypeInputLayout = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT;
		PipelineStateObject.InputLayout.pInputElementDescs = (D3D12_INPUT_ELEMENT_DESC[]){
			{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 }};
		PipelineStateObject.InputLayout.NumElements = 2;

		PipelineStateObject.ObjectTypeRTVFormats = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS;
		PipelineStateObject.RTVFormats.RTFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
		PipelineStateObject.RTVFormats.NumRenderTargets = 1;

		D3D12_PIPELINE_STATE_STREAM_DESC PsoStreamDesc = { 0 };
		PsoStreamDesc.SizeInBytes = sizeof(PipelineStateObject);
		PsoStreamDesc.pPipelineStateSubobjectStream = &PipelineStateObject;

		THROW_ON_FAIL(ID3D12Device10_CreatePipelineState(Device, &PsoStreamDesc, &IID_ID3D12PipelineState, &DxObjects.PipelineState));
		THROW_ON_FAIL(ID3D12PipelineState_SetName(DxObjects.PipelineState, L"PipelineState"));

		THROW_ON_FALSE(UnmapViewOfFile(VertexShaderBytecode));
		THROW_ON_FALSE(CloseHandle(VertexShaderFileMap));
		THROW_ON_FALSE(CloseHandle(VertexShaderFile));

		THROW_ON_FALSE(UnmapViewOfFile(PixelShaderBytecode));
		THROW_ON_FALSE(CloseHandle(PixelShaderFileMap));
		THROW_ON_FALSE(CloseHandle(PixelShaderFile));
	}

	THROW_ON_FAIL(ID3D12Device10_CreateCommandList(Device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, DxObjects.CommandAllocators[SyncObjects.FrameIndex], DxObjects.PipelineState, &IID_ID3D12GraphicsCommandList7, &DxObjects.CommandList));
	THROW_ON_FAIL(ID3D12GraphicsCommandList7_SetName(DxObjects.CommandList, L"CommandList"));

	THROW_ON_FAIL(ID3D12Device10_CreateCommandList(Device, 0, D3D12_COMMAND_LIST_TYPE_COPY, DxObjects.CopyCommandAllocator, NULL, &IID_ID3D12GraphicsCommandList7, &DxObjects.CopyCommandList));
	THROW_ON_FAIL(ID3D12GraphicsCommandList7_Close(DxObjects.CopyCommandList));
	THROW_ON_FAIL(ID3D12GraphicsCommandList7_SetName(DxObjects.CopyCommandList, L"CopyCommandList"));

	ID3D12Resource* VertexBufferUpload;

	{
		struct Vertex QuadVertices[TEXTURE_COUNT * 4];
		UINT Index = 0;
		static const float OffsetX = 0.15f;
		float MarginX = OffsetX / 10.0f;
		float StartX = (GRID_WIDTH / 2.0f) * -(OffsetX + MarginX) + MarginX / 2.0f;
		float OffsetY = OffsetX * ((float)(WindowRect.right - WindowRect.left) / (float)(WindowRect.bottom - WindowRect.top));
		float MarginY = OffsetY / 10.0f;
		float Y = (GRID_HEIGHT / 2.0f) * (OffsetY + MarginY) - MarginY / 2.0f;
		for (UINT Row = 0; Row < GRID_HEIGHT; Row++)
		{
			float x = StartX;
			for (UINT Column = 0; Column < GRID_WIDTH; Column++)
			{
				QuadVertices[Index++] = (struct Vertex){ { x, Y - OffsetY, 0.0f }, { 0.0f, 0.0f } };
				QuadVertices[Index++] = (struct Vertex){ { x, Y, 0.0f }, { 0.0f, 1.0f } };
				QuadVertices[Index++] = (struct Vertex){ { x + OffsetX, Y - OffsetY, 0.0f }, { 1.0f, 0.0f } };
				QuadVertices[Index++] = (struct Vertex){ { x + OffsetX, Y, 0.0f }, { 1.0f, 1.0f } };
				x += OffsetX + MarginX;
			}
			Y -= OffsetY + MarginY;
		}

		{
			D3D12_RESOURCE_DESC BufferDesc = { 0 };
			BufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			BufferDesc.Alignment = 0;
			BufferDesc.Width = sizeof(QuadVertices);
			BufferDesc.Height = 1;
			BufferDesc.DepthOrArraySize = 1;
			BufferDesc.MipLevels = 1;
			BufferDesc.Format = DXGI_FORMAT_UNKNOWN;
			BufferDesc.SampleDesc.Count = 1;
			BufferDesc.SampleDesc.Quality = 0;
			BufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			BufferDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

			{
				D3D12_HEAP_PROPERTIES HeapProperties = { 0 };
				HeapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
				HeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
				HeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

				THROW_ON_FAIL(ID3D12Device10_CreateCommittedResource(
					Device,
					&HeapProperties,
					D3D12_HEAP_FLAG_NONE,
					&BufferDesc,
					D3D12_RESOURCE_STATE_COMMON,
					NULL,
					&IID_ID3D12Resource, &DxObjects.VertexBuffer));
			}

			{
				D3D12_HEAP_PROPERTIES HeapProperties = { 0 };
				HeapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;
				HeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
				HeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

				THROW_ON_FAIL(ID3D12Device10_CreateCommittedResource(
					Device,
					&HeapProperties,
					D3D12_HEAP_FLAG_NONE,
					&BufferDesc,
					D3D12_RESOURCE_STATE_GENERIC_READ,
					NULL,
					&IID_ID3D12Resource,
					&VertexBufferUpload));
			}
		}

		THROW_ON_FAIL(ID3D12Resource_SetName(DxObjects.VertexBuffer, L"VertexBuffer"));

		{
			void* MappedData;
			THROW_ON_FAIL(ID3D12Resource_Map(VertexBufferUpload, 0, NULL, &MappedData));
			memcpy(MappedData, QuadVertices, sizeof(QuadVertices));
			ID3D12Resource_Unmap(VertexBufferUpload, 0, NULL);
		}

		ID3D12GraphicsCommandList7_CopyBufferRegion(DxObjects.CommandList, DxObjects.VertexBuffer, 0, VertexBufferUpload, 0, sizeof(QuadVertices));

		{
			D3D12_BUFFER_BARRIER BufferBarrier = { 0 };
			BufferBarrier.SyncBefore = D3D12_BARRIER_SYNC_COPY;
			BufferBarrier.SyncAfter = D3D12_BARRIER_SYNC_DRAW;
			BufferBarrier.AccessBefore = D3D12_BARRIER_ACCESS_COPY_DEST;
			BufferBarrier.AccessAfter = D3D12_BARRIER_ACCESS_VERTEX_BUFFER;
			BufferBarrier.pResource = DxObjects.VertexBuffer;
			BufferBarrier.Offset = 0;
			BufferBarrier.Size = sizeof(QuadVertices);

			D3D12_BARRIER_GROUP ResourceBarrier = { 0 };
			ResourceBarrier.Type = D3D12_BARRIER_TYPE_BUFFER;
			ResourceBarrier.NumBarriers = 1;
			ResourceBarrier.pBufferBarriers = &BufferBarrier;
			ID3D12GraphicsCommandList7_Barrier(DxObjects.CommandList, 1, &ResourceBarrier);
		}

		DxObjects.VertexBufferView.BufferLocation = ID3D12Resource_GetGPUVirtualAddress(DxObjects.VertexBuffer);
		DxObjects.VertexBufferView.StrideInBytes = sizeof(struct Vertex);
		DxObjects.VertexBufferView.SizeInBytes = sizeof(QuadVertices);
	}

	THROW_ON_FAIL(ID3D12GraphicsCommandList7_Close(DxObjects.CommandList));
	ID3D12CommandQueue_ExecuteCommandLists(DxObjects.CommandQueue, 1, &DxObjects.CommandList);

	for (int i = 0; i < FRAME_COUNT; i++)
	{
		THROW_ON_FAIL(ID3D12Device10_CreateFence(Device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, &SyncObjects.Fence[i]));
		SyncObjects.FenceValues[i] = 0;
	}
	
	SyncObjects.FenceValues[SyncObjects.FrameIndex]++;

	SyncObjects.FenceEvent = CreateEventW(NULL, FALSE, FALSE, NULL);

	VALIDATE_HANDLE(SyncObjects.FenceEvent);

	WaitForPreviousFrame(&DxObjects, &SyncObjects, DxObjects.CommandQueue);

	THROW_ON_FALSE(ID3D12Resource_Release(VertexBufferUpload));

	THROW_ON_FALSE(SetWindowLongPtrW(Window, GWLP_WNDPROC, (LONG_PTR)WndProc) != 0);

	DispatchMessageW(&(MSG) {
		.hwnd = Window,
		.message = WM_INIT,
		.wParam = (WPARAM)&(struct WindowProcPayload)
		{
			.DxObjects = &DxObjects,
			.SyncObjects = &SyncObjects
		},
		.lParam = 0
	});

	DispatchMessageW(&(MSG) {
		.hwnd = Window,
		.message = WM_SIZE,
		.wParam = SIZE_RESTORED,
		.lParam = MAKELONG(WindowRect.right - WindowRect.left, WindowRect.bottom - WindowRect.top)
	});

	DispatchMessageW(&(MSG) {
		.hwnd = Window,
		.message = WM_KEYDOWN,
		.wParam = VK_SPACE,
		.lParam = 0
	});

	MSG Message = { 0 };
	while (Message.message != WM_QUIT)
	{
		if (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
		{
			TranslateMessage(&Message);
			DispatchMessageW(&Message);
		}
	}

	WaitForPreviousFrame(&DxObjects, &SyncObjects, DxObjects.CommandQueue);

	for (int i = 0; i < FRAME_COUNT; i++)
	{
		THROW_ON_FAIL(ID3D12Fence_Release(SyncObjects.Fence[i]));
	}

	if(DxObjects.TextureHeap)
		THROW_ON_FAIL(ID3D12Heap_Release(DxObjects.TextureHeap));

	THROW_ON_FAIL(ID3D12Resource_Release(DxObjects.VertexBuffer));

	for (int i = 0; i < TEXTURE_COUNT; i++)
	{
		THROW_ON_FAIL(ID3D12Resource_Release(DxObjects.Textures[i]));
	}

	THROW_ON_FAIL(ID3D12PipelineState_Release(DxObjects.PipelineState));

	THROW_ON_FAIL(ID3D12RootSignature_Release(DxObjects.RootSignature));

	THROW_ON_FAIL(ID3D12GraphicsCommandList7_Release(DxObjects.CommandList));
	THROW_ON_FAIL(ID3D12GraphicsCommandList7_Release(DxObjects.CopyCommandList));
	
	THROW_ON_FAIL(ID3D12CommandAllocator_Release(DxObjects.CopyCommandAllocator));
	
	for (int i = 0; i < FRAME_COUNT; i++)
	{
		THROW_ON_FAIL(ID3D12CommandAllocator_Release(DxObjects.CommandAllocators[i]));
	}

	for(int i = 0; i < FRAME_COUNT; i++)
	{
		THROW_ON_FAIL(ID3D12Resource_Release(DxObjects.RenderTargets[i]));
	}

	THROW_ON_FAIL(ID3D12DescriptorHeap_Release(DxObjects.RtvHeap));
	THROW_ON_FAIL(ID3D12DescriptorHeap_Release(DxObjects.SrvHeap));

	THROW_ON_FAIL(IDXGISwapChain3_Release(DxObjects.SwapChain));
	THROW_ON_FAIL(ID3D12CommandQueue_Release(DxObjects.CommandQueue));
	THROW_ON_FAIL(ID3D12CommandQueue_Release(DxObjects.CopyQueue));
	THROW_ON_FAIL(IDXGIAdapter3_Release(DxObjects.Adapter));
	THROW_ON_FAIL(ID3D12Device10_Release(Device));
	THROW_ON_FAIL(ID3D12Device10_Release(Device));//for some reason the Device object needs to be released twice. probably a driver bug \o/
	THROW_ON_FALSE(CloseHandle(SyncObjects.FenceEvent));

#ifdef _DEBUG
	{
		IDXGIDebug1* DxgiDebug;
		THROW_ON_FAIL(DXGIGetDebugInterface1(0, &IID_IDXGIDebug1, &DxgiDebug));
		THROW_ON_FAIL(IDXGIDebug1_ReportLiveObjects(DxgiDebug, DXGI_DEBUG_ALL, DXGI_DEBUG_RLO_DETAIL | DXGI_DEBUG_RLO_IGNORE_INTERNAL));
	}
#endif
	return 0;
}

LRESULT CALLBACK PreInitProc(HWND Window, UINT message, WPARAM wParam, LPARAM lParam)
{
	switch (message)
	{
	case WM_DESTROY:
		PostQuitMessage(0);
		break;
	default:
		return DefWindowProcW(Window, message, wParam, lParam);
	}
	return 0;
}

LRESULT CALLBACK IdleProc(HWND Window, UINT message, WPARAM wParam, LPARAM lParam)
{
	switch (message)
	{
	case WM_PAINT:
		Sleep(25);
		break;
	case WM_SIZE:
		if (wParam == SIZE_RESTORED)
			THROW_ON_FALSE(SetWindowLongPtrA(Window, GWLP_WNDPROC, (LONG_PTR)WndProc) != 0);
		break;
	case WM_DESTROY:
		PostQuitMessage(0);
		break;
	default:
		return DefWindowProcW(Window, message, wParam, lParam);
	}
	return 0;
}

LRESULT CALLBACK WndProc(HWND Window, UINT message, WPARAM wParam, LPARAM lParam)
{
	static struct
	{
		UINT WindowWidth;
		UINT WindowHeight;

		bool bFullScreen;
		bool bVsync;

		D3D12_VIEWPORT Viewport;
		D3D12_RECT ScissorRect;
	} WindowDetails = { 0 };


	static bool bPlacedResources = true;

	static struct DxObjects* DxObjects = NULL;
	static struct SyncObjects* SyncObjects = NULL;

	switch (message)
	{
	case WM_INIT:
	{
		WindowDetails.Viewport.TopLeftX = 0.0f;
		WindowDetails.Viewport.TopLeftY = 0.0f;
		WindowDetails.Viewport.MinDepth = 0;
		WindowDetails.Viewport.MaxDepth = 0;

		WindowDetails.ScissorRect.left = 0;
		WindowDetails.ScissorRect.top = 0;

		DxObjects = ((struct WindowProcPayload*)wParam)->DxObjects;
		SyncObjects = ((struct WindowProcPayload*)wParam)->SyncObjects;
		break;
	}
	case WM_SIZE:
	{
		if (wParam == SIZE_MINIMIZED)
		{
			THROW_ON_FALSE(SetWindowLongPtrW(Window, GWLP_WNDPROC, (LONG_PTR)IdleProc) != 0);
			break;
		}

		if (WindowDetails.WindowWidth == LOWORD(lParam) && WindowDetails.WindowHeight == HIWORD(lParam))
			break;

		WindowDetails.WindowWidth = LOWORD(lParam);
		WindowDetails.WindowHeight = HIWORD(lParam);

		WindowDetails.Viewport.Width = WindowDetails.WindowWidth;
		WindowDetails.Viewport.Height = WindowDetails.WindowHeight;

		WindowDetails.ScissorRect.right = WindowDetails.WindowWidth;
		WindowDetails.ScissorRect.bottom = WindowDetails.WindowHeight;

		WaitForPreviousFrame(DxObjects, SyncObjects, DxObjects->CommandQueue);

		if (DxObjects->RenderTargets[0])
		{
			for (int i = 0; i < FRAME_COUNT; i++)
			{
				THROW_ON_FAIL(ID3D12Resource_Release(DxObjects->RenderTargets[i]));
				SyncObjects->FenceValues[i] = SyncObjects->FenceValues[SyncObjects->FrameIndex] + 1;
			}
		}

		THROW_ON_FAIL(IDXGISwapChain3_ResizeBuffers(DxObjects->SwapChain, FRAME_COUNT, WindowDetails.WindowWidth, WindowDetails.WindowHeight, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING));

		SyncObjects->FrameIndex = IDXGISwapChain3_GetCurrentBackBufferIndex(DxObjects->SwapChain);

		{
			D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle;
			ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(DxObjects->RtvHeap, &RtvHandle);

			for (int i = 0; i < FRAME_COUNT; i++)
			{
				THROW_ON_FAIL(IDXGISwapChain3_GetBuffer(DxObjects->SwapChain, i, &IID_ID3D12Resource, &DxObjects->RenderTargets[i]));
				ID3D12Device10_CreateRenderTargetView(Device, DxObjects->RenderTargets[i], NULL, RtvHandle);
				RtvHandle.ptr += DxObjects->RtvDescriptorSize;
			}
		}
		break;
	}
	case WM_KEYDOWN:
		switch ((UINT8)wParam)
		{
		case VK_SPACE:
		{
			bPlacedResources = !bPlacedResources;

			WaitForPreviousFrame(DxObjects, SyncObjects, DxObjects->CommandQueue);

			for (int i = 0; i < TEXTURE_COUNT; i++)
			{
				if(DxObjects->Textures[i])
					THROW_ON_FAIL(ID3D12Resource_Release(DxObjects->Textures[i]));
				DxObjects->Textures[i] = NULL;
			}

			THROW_ON_FAIL(ID3D12CommandAllocator_Reset(DxObjects->CopyCommandAllocator));
			THROW_ON_FAIL(ID3D12GraphicsCommandList7_Reset(DxObjects->CopyCommandList, DxObjects->CopyCommandAllocator, NULL));

			D3D12_RESOURCE_DESC TextureDesc = { 0 };
			TextureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
			TextureDesc.Alignment = 0;
			TextureDesc.Width = TEXTURE_WIDTH;
			TextureDesc.Height = TEXTURE_HEIGHT;
			TextureDesc.DepthOrArraySize = 1;
			TextureDesc.MipLevels = 1;
			TextureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			TextureDesc.SampleDesc.Count = 1;
			TextureDesc.SampleDesc.Quality = 0;
			TextureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
			TextureDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

			if (bPlacedResources)
			{
				TextureDesc.Alignment = D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT;
				D3D12_RESOURCE_ALLOCATION_INFO Info;
				ID3D12Device10_GetResourceAllocationInfo(Device, &Info, 0, 1, &TextureDesc);

				if (Info.Alignment != D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT)
				{
					TextureDesc.Alignment = 0;
					ID3D12Device10_GetResourceAllocationInfo(Device, &Info, 0, 1, &TextureDesc);
				}

				{
					D3D12_HEAP_DESC HeapDesc = { 0 };
					HeapDesc.SizeInBytes = TEXTURE_COUNT * Info.SizeInBytes;
					HeapDesc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
					HeapDesc.Properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
					HeapDesc.Properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
					HeapDesc.Alignment = 0;
					HeapDesc.Flags = D3D12_HEAP_FLAG_DENY_BUFFERS | D3D12_HEAP_FLAG_DENY_RT_DS_TEXTURES;
					THROW_ON_FAIL(ID3D12Device10_CreateHeap(Device, &HeapDesc, &IID_ID3D12Heap, &DxObjects->TextureHeap));
				}

				for (UINT i = 0; i < TEXTURE_COUNT; i++)
				{
					THROW_ON_FAIL(ID3D12Device10_CreatePlacedResource(
						Device,
						DxObjects->TextureHeap,
						i * Info.SizeInBytes,
						&TextureDesc,
						D3D12_RESOURCE_STATE_COMMON,
						NULL,
						&IID_ID3D12Resource,
						&DxObjects->Textures[i]));

					THROW_ON_FAIL(ID3D12Resource_SetName(DxObjects->Textures[i], L"Texture Resource"));
				}

				{
					D3D12_TEXTURE_BARRIER TextureBarriers[TEXTURE_COUNT] = { 0 };
					for (int i = 0; i < TEXTURE_COUNT; i++)
					{
						TextureBarriers[i].SyncBefore = D3D12_BARRIER_SYNC_ALL;
						TextureBarriers[i].SyncAfter = D3D12_BARRIER_SYNC_ALL;
						TextureBarriers[i].AccessBefore = D3D12_BARRIER_ACCESS_NO_ACCESS;
						TextureBarriers[i].AccessAfter = D3D12_BARRIER_ACCESS_COMMON;
						TextureBarriers[i].LayoutBefore = D3D12_BARRIER_LAYOUT_UNDEFINED;
						TextureBarriers[i].LayoutAfter = D3D12_BARRIER_LAYOUT_COMMON;
						TextureBarriers[i].pResource = DxObjects->Textures[i];
						TextureBarriers[i].Flags = D3D12_TEXTURE_BARRIER_FLAG_NONE;
					}

					D3D12_BARRIER_GROUP ResourceBarrier = { 0 };
					ResourceBarrier.Type = D3D12_BARRIER_TYPE_TEXTURE;
					ResourceBarrier.NumBarriers = ARRAYSIZE(TextureBarriers);
					ResourceBarrier.pTextureBarriers = TextureBarriers;

					ID3D12GraphicsCommandList7_Barrier(DxObjects->CopyCommandList, 1, &ResourceBarrier);
				}
			}
			else
			{
				if (DxObjects->TextureHeap)
					THROW_ON_FAIL(ID3D12Heap_Release(DxObjects->TextureHeap));

				DxObjects->TextureHeap = NULL;

				
				for (int i = 0; i < TEXTURE_COUNT; i++)
				{
					if (DxObjects->Textures[i])
						THROW_ON_FAIL(ID3D12Resource_Release(DxObjects->Textures[i]));
					DxObjects->Textures[i] = NULL;
				}

				for (int i = 0; i < TEXTURE_COUNT; i++)
				{
					D3D12_HEAP_PROPERTIES HeapProperties = { 0 };
					HeapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
					HeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
					HeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

					THROW_ON_FAIL(ID3D12Device10_CreateCommittedResource(
						Device,
						&HeapProperties,
						D3D12_HEAP_FLAG_NONE,
						&TextureDesc,
						D3D12_RESOURCE_STATE_COMMON,
						NULL,
						&IID_ID3D12Resource,
						&DxObjects->Textures[i]));
				}
			}

			ID3D12Resource* UploadResources[TEXTURE_COUNT];

			srand(100);

			D3D12_CPU_DESCRIPTOR_HANDLE CpuHandle = DxObjects->SrvHeapCpuHandle;

			for (UINT i = 0; i < TEXTURE_COUNT; i++)
			{
				{
					D3D12_HEAP_PROPERTIES HeapProperties = { 0 };
					HeapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;
					HeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
					HeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

					D3D12_RESOURCE_DESC ResourceDesc = { 0 };
					ResourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
					ResourceDesc.Alignment = 0;
					ResourceDesc.Width = RoundUpToNearestMultiple(TEXTURE_WIDTH * TEXTURE_BPP, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT) * TEXTURE_HEIGHT;//todo: last row doesn't need padding
					ResourceDesc.Height = 1;
					ResourceDesc.DepthOrArraySize = 1;
					ResourceDesc.MipLevels = 1;
					ResourceDesc.Format = DXGI_FORMAT_UNKNOWN;
					ResourceDesc.SampleDesc.Count = 1;
					ResourceDesc.SampleDesc.Quality = 0;
					ResourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
					ResourceDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

					THROW_ON_FAIL(ID3D12Device10_CreateCommittedResource(
						Device,
						&HeapProperties,
						D3D12_HEAP_FLAG_NONE,
						&ResourceDesc,
						D3D12_RESOURCE_STATE_GENERIC_READ,
						NULL,
						&IID_ID3D12Resource,
						&UploadResources[i]));
				}

				const UINT RowPitch = TEXTURE_WIDTH * TEXTURE_BPP;
				const UINT CellPitch = RowPitch >> 3;
				const UINT CellHeight = TEXTURE_WIDTH >> 3;
				const UINT TextureSize = RowPitch * TEXTURE_HEIGHT;

				UINT8 Texture[TEXTURE_WIDTH * TEXTURE_BPP * TEXTURE_HEIGHT];

				const UINT8 R = rand() & 0xff;
				const UINT8 G = rand() & 0xff;
				const UINT8 B = rand() & 0xff;

				for (UINT n = 0; n < TextureSize; n += TEXTURE_BPP)
				{
					UINT x = n % RowPitch;
					UINT y = n / RowPitch;
					UINT i = x / CellPitch;
					UINT j = y / CellHeight;

					if (i % 2 == j % 2)
					{
						Texture[n] = 0x00;        // R
						Texture[n + 1] = 0x00;    // G
						Texture[n + 2] = 0x00;    // B
						Texture[n + 3] = 0xff;    // A
					}
					else
					{
						Texture[n] = R;            // R
						Texture[n + 1] = G;        // G
						Texture[n + 2] = B;        // B
						Texture[n + 3] = 0xff;     // A
					}
				}

				D3D12_SUBRESOURCE_DATA TextureData = { 0 };
				TextureData.RowPitch = TEXTURE_WIDTH * TEXTURE_BPP;

				{
					const int RowPitch = RoundUpToNearestMultiple(TEXTURE_WIDTH * TEXTURE_BPP, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);

					void* MappedData;
					THROW_ON_FAIL(ID3D12Resource_Map(UploadResources[i], 0, NULL, &MappedData));

					for (UINT y = 0; y < TEXTURE_HEIGHT; y++)
					{
						memcpy(OffsetPointer(MappedData, RowPitch * y), Texture + TEXTURE_WIDTH * TEXTURE_BPP * y, RowPitch);
					}

					ID3D12Resource_Unmap(UploadResources[i], 0, NULL);

					D3D12_TEXTURE_COPY_LOCATION Dst = { 0 };
					Dst.pResource = DxObjects->Textures[i];
					Dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
					Dst.SubresourceIndex = 0;

					D3D12_TEXTURE_COPY_LOCATION Src = { 0 };
					Src.pResource = UploadResources[i];
					Src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
					Src.PlacedFootprint.Offset = 0;
					Src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
					Src.PlacedFootprint.Footprint.Width = TEXTURE_WIDTH;
					Src.PlacedFootprint.Footprint.Height = TEXTURE_HEIGHT;
					Src.PlacedFootprint.Footprint.Depth = 1;
					Src.PlacedFootprint.Footprint.RowPitch = RowPitch;

					ID3D12GraphicsCommandList7_CopyTextureRegion(DxObjects->CopyCommandList, &Dst, 0, 0, 0, &Src, NULL);
				}

				D3D12_SHADER_RESOURCE_VIEW_DESC SrvDesc = { 0 };
				SrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
				SrvDesc.Format = TextureDesc.Format;
				SrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
				SrvDesc.Texture2D.MipLevels = TextureDesc.MipLevels;

				ID3D12Device10_CreateShaderResourceView(Device, DxObjects->Textures[i], &SrvDesc, CpuHandle);
				CpuHandle.ptr += DxObjects->SrvDescriptorSize;
			}

			THROW_ON_FAIL(ID3D12GraphicsCommandList7_Close(DxObjects->CopyCommandList));

			ID3D12CommandQueue_ExecuteCommandLists(DxObjects->CopyQueue, 1, &DxObjects->CopyCommandList);

			WaitForPreviousFrame(DxObjects, SyncObjects, DxObjects->CopyQueue);

			for (int i = 0; i < TEXTURE_COUNT; i++)
			{
				THROW_ON_FAIL(ID3D12Resource_Release(UploadResources[i]));
			}
			}
			break;
			case VK_ESCAPE:
				THROW_ON_FALSE(DestroyWindow(Window));
				break;
			case 'V':
				if (!(lParam & 1 << 30))
					WindowDetails.bVsync = !WindowDetails.bVsync;
				break;
		}
		break;
	case WM_SYSKEYDOWN:
		if (wParam == VK_RETURN && (lParam & 0x60000000) == 0x20000000)
		{
			WindowDetails.bFullScreen = !WindowDetails.bFullScreen;

			if (WindowDetails.bFullScreen)
			{
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_EXSTYLE, WS_EX_TOPMOST) != 0);
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_STYLE, 0) != 0);

				THROW_ON_FALSE(ShowWindow(Window, SW_SHOWMAXIMIZED));
			}
			else
			{
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_STYLE, WS_OVERLAPPEDWINDOW) != 0);
				THROW_ON_FALSE(SetWindowLongPtrW(Window, GWL_EXSTYLE, 0) != 0);

				THROW_ON_FALSE(ShowWindow(Window, SW_SHOWMAXIMIZED));
			}
		}
		break;
	case WM_PAINT:
	{
		THROW_ON_FAIL(ID3D12CommandAllocator_Reset(DxObjects->CommandAllocators[SyncObjects->FrameIndex]));

		THROW_ON_FAIL(ID3D12GraphicsCommandList7_Reset(DxObjects->CommandList, DxObjects->CommandAllocators[SyncObjects->FrameIndex], DxObjects->PipelineState));

		ID3D12GraphicsCommandList7_SetGraphicsRootSignature(DxObjects->CommandList, DxObjects->RootSignature);

		ID3D12GraphicsCommandList7_SetDescriptorHeaps(DxObjects->CommandList, 1, &DxObjects->SrvHeap);

		ID3D12GraphicsCommandList7_RSSetViewports(DxObjects->CommandList, 1, &WindowDetails.Viewport);
		ID3D12GraphicsCommandList7_RSSetScissorRects(DxObjects->CommandList, 1, &WindowDetails.ScissorRect);

		{
			D3D12_TEXTURE_BARRIER TextureBarrier = { 0 };
			TextureBarrier.SyncBefore = D3D12_BARRIER_SYNC_ALL;
			TextureBarrier.SyncAfter = D3D12_BARRIER_SYNC_RENDER_TARGET;
			TextureBarrier.AccessBefore = D3D12_BARRIER_ACCESS_COMMON;
			TextureBarrier.AccessAfter = D3D12_BARRIER_ACCESS_RENDER_TARGET;
			TextureBarrier.LayoutBefore = D3D12_BARRIER_LAYOUT_PRESENT;
			TextureBarrier.LayoutAfter = D3D12_BARRIER_LAYOUT_RENDER_TARGET;
			TextureBarrier.pResource = DxObjects->RenderTargets[SyncObjects->FrameIndex];
			TextureBarrier.Flags = D3D12_TEXTURE_BARRIER_FLAG_NONE;

			D3D12_BARRIER_GROUP ResourceBarrier = { 0 };
			ResourceBarrier.Type = D3D12_BARRIER_TYPE_TEXTURE;
			ResourceBarrier.NumBarriers = 1;
			ResourceBarrier.pTextureBarriers = &TextureBarrier;
			ID3D12GraphicsCommandList7_Barrier(DxObjects->CommandList, 1, &ResourceBarrier);
		}

		D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle;
		ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(DxObjects->RtvHeap, &RtvHandle);
		RtvHandle.ptr += SyncObjects->FrameIndex * DxObjects->RtvDescriptorSize;

		ID3D12GraphicsCommandList7_OMSetRenderTargets(DxObjects->CommandList, 1, &RtvHandle, FALSE, NULL);

		ID3D12GraphicsCommandList7_ClearRenderTargetView(DxObjects->CommandList, RtvHandle, ((const float[]) { 0.0f, 0.2f, 0.4f, 1.0f }), 0, NULL);

		ID3D12GraphicsCommandList7_IASetPrimitiveTopology(DxObjects->CommandList, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
		ID3D12GraphicsCommandList7_IASetVertexBuffers(DxObjects->CommandList, 0, 1, &DxObjects->VertexBufferView);

		D3D12_GPU_DESCRIPTOR_HANDLE SrvHandle = DxObjects->SrvHeapGpuHandle;

		for (UINT i = 0; i < TEXTURE_COUNT; i++)
		{
			ID3D12GraphicsCommandList7_SetGraphicsRootDescriptorTable(DxObjects->CommandList, 0, SrvHandle);
			ID3D12GraphicsCommandList7_DrawInstanced(DxObjects->CommandList, 4, 1, i * 4, 0);
			SrvHandle.ptr += DxObjects->SrvDescriptorSize;
		}

		{
			D3D12_TEXTURE_BARRIER TextureBarrier = { 0 };
			TextureBarrier.SyncBefore = D3D12_BARRIER_SYNC_RENDER_TARGET;
			TextureBarrier.SyncAfter = D3D12_BARRIER_SYNC_ALL;
			TextureBarrier.AccessBefore = D3D12_BARRIER_ACCESS_RENDER_TARGET;
			TextureBarrier.AccessAfter = D3D12_BARRIER_ACCESS_COMMON;
			TextureBarrier.LayoutBefore = D3D12_BARRIER_LAYOUT_RENDER_TARGET;
			TextureBarrier.LayoutAfter = D3D12_BARRIER_LAYOUT_PRESENT;
			TextureBarrier.pResource = DxObjects->RenderTargets[SyncObjects->FrameIndex];
			TextureBarrier.Flags = D3D12_TEXTURE_BARRIER_FLAG_NONE;

			D3D12_BARRIER_GROUP ResourceBarrier = { 0 };
			ResourceBarrier.Type = D3D12_BARRIER_TYPE_TEXTURE;
			ResourceBarrier.NumBarriers = 1;
			ResourceBarrier.pTextureBarriers = &TextureBarrier;
			ID3D12GraphicsCommandList7_Barrier(DxObjects->CommandList, 1, &ResourceBarrier);
		}

		THROW_ON_FAIL(ID3D12GraphicsCommandList7_Close(DxObjects->CommandList));

		ID3D12CommandQueue_ExecuteCommandLists(DxObjects->CommandQueue, 1, &DxObjects->CommandList);

		DXGI_QUERY_VIDEO_MEMORY_INFO MemoryInfo;
		IDXGIAdapter3_QueryVideoMemoryInfo(DxObjects->Adapter, 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &MemoryInfo);

		WCHAR Text[100] = { 0 };
		WCHAR UsageString[20] = { 0 };

		{
			static const UINT64 MB = 1 << 20;
			static const UINT64 KB = 1 << 10;
			if (MemoryInfo.CurrentUsage > MB)
			{
				swprintf_s(UsageString, ARRAYSIZE(UsageString), L"%.1f MB", (float)MemoryInfo.CurrentUsage / MB);
			}
			else if (MemoryInfo.CurrentUsage > KB)
			{
				swprintf_s(UsageString, ARRAYSIZE(UsageString), L"%.1f KB", (float)MemoryInfo.CurrentUsage / KB);
			}
			else
			{
				swprintf_s(UsageString, ARRAYSIZE(UsageString), L"%I64d B", MemoryInfo.CurrentUsage);
			}

			swprintf_s(Text, ARRAYSIZE(Text), L"D3D12 Small Resources Sample: [ResourceType: %s] - Memory Used: %s", bPlacedResources ? L"Placed" : L"Committed", UsageString);
		}

		THROW_ON_FALSE(SetWindowTextW(Window, Text));

		THROW_ON_FAIL(IDXGISwapChain3_Present(DxObjects->SwapChain, 1, 0));

		WaitForPreviousFrame(DxObjects, SyncObjects, DxObjects->CommandQueue);
	}
	break;
	case WM_DESTROY:
		PostQuitMessage(0);
		break;
	default:
		return DefWindowProcW(Window, message, wParam, lParam);
	}
	return 0;
}

inline void WaitForPreviousFrame(struct DxObjects* restrict DxObjects, struct SyncObjects* restrict SyncObjects, ID3D12CommandQueue* restrict Queue)
{
	SyncObjects->FrameIndex = IDXGISwapChain3_GetCurrentBackBufferIndex(DxObjects->SwapChain);
	THROW_ON_FAIL(ID3D12CommandQueue_Signal(Queue, SyncObjects->Fence[SyncObjects->FrameIndex], ++SyncObjects->FenceValues[SyncObjects->FrameIndex]));

	if (ID3D12Fence_GetCompletedValue(SyncObjects->Fence[SyncObjects->FrameIndex]) < SyncObjects->FenceValues[SyncObjects->FrameIndex])
	{
		THROW_ON_FAIL(ID3D12Fence_SetEventOnCompletion(SyncObjects->Fence[SyncObjects->FrameIndex], SyncObjects->FenceValues[SyncObjects->FrameIndex], SyncObjects->FenceEvent));
		THROW_ON_FALSE(WaitForSingleObject(SyncObjects->FenceEvent, INFINITE) == WAIT_OBJECT_0);
	}
}
