function(transcribe_windows_debug_dll output path)
    string(TOLOWER "${path}" path)
    if(path MATCHES "(^|/)debug/|_debug\\.dll$"
       OR path MATCHES "(^|/)openvino(_(.*_(plugin|frontend)|c|genai(_c)?|tokenizers))?d\\.dll$"
       OR path MATCHES "(^|/)(ucrtbase|(concrt|msvcp|vcruntime)[0-9_]+)d\\.dll$")
        set(${output} TRUE PARENT_SCOPE)
    else()
        set(${output} FALSE PARENT_SCOPE)
    endif()
endfunction()
