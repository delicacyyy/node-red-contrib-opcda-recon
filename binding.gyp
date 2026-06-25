{
  "targets": [
    {
      "target_name": "opcda_recon",
      "sources": [
        "src/addon.cpp",
        "src/opc_guids.c"
      ],
      "include_dirs": [
        "C:/Program Files (x86)/Common Files/OPC Foundation/Include"
      ],
      "defines": [
        "NAPI_VERSION=10",
        "_WIN32_DCOM",
        "NOMINMAX",
        "UNICODE",
        "_UNICODE"
      ],
      "libraries": [
        "ole32.lib",
        "oleaut32.lib",
        "uuid.lib",
        "rpcrt4.lib"
      ],
      "msvs_settings": {
        "VCCLCompilerTool": {
          "ExceptionHandling": 1,
          "AdditionalOptions": [
            "/std:c++20",
            "/utf-8",
            "/EHsc"
          ]
        }
      }
    }
  ]
}
