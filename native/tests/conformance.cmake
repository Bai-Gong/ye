cmake_minimum_required(VERSION 3.24)
set(dir "${CMAKE_CURRENT_BINARY_DIR}/一致性 test")
file(MAKE_DIRECTORY "${dir}")
set(manifest "${dir}/manifest.toml")
file(WRITE "${dir}/sample.bin" "abc")
file(WRITE "${manifest}" [=[manifest_version = 1
[[vector]]
name="sample"
codec="unsupported"
container="bin"
set="local"
source="local"
sha256="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
[[vector]]
name="absent"
codec="aac"
container="mp4"
source="local"
sha256="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
[[pending_vector]]
name="pending"
source="offline"
]=])
function(check result pattern)
    execute_process(COMMAND "${RUN}" --manifest "${manifest}" --cache "${dir}" ${ARGN}
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT "${rc}" STREQUAL "${result}" OR NOT out MATCHES "${pattern}")
        message(FATAL_ERROR "expected ${result} / ${pattern}, got ${rc} / ${out} ${err}")
    endif()
endfunction()
check(0 "CONFORMANCE ran=0 skipped=2 failed=0 sha_ok=1[\r\n]+CONFORMANCE pending=1")
check(0 "CONFORMANCE ran=0 skipped=1 failed=0 sha_ok=1" --set local)
check(2 "selected=0/2" --set typo)
file(WRITE "${dir}/sample.bin" "different")
check(0 "CONFORMANCE ran=0 skipped=2 failed=0 sha_ok=0")
file(REMOVE "${dir}/sample.bin" "${manifest}")
