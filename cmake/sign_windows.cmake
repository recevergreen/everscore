# Authenticode-signs one Windows executable with osslsigncode:
#   cmake -P sign_windows.cmake -DFILE=x.exe -DCERT=cert.pfx -DTOOL=/path/osslsigncode
# The certificate password is read from EVERSCORE_WIN_CERT_PASSWORD so it
# never lands in the build files. Timestamped, so the signature outlives the
# certificate.
set(_pass "$ENV{EVERSCORE_WIN_CERT_PASSWORD}")
execute_process(
    COMMAND "${TOOL}" sign -pkcs12 "${CERT}" -pass "${_pass}" -n "everscore" -h sha256
            -t http://timestamp.digicert.com -in "${FILE}" -out "${FILE}.signed"
    RESULT_VARIABLE rc OUTPUT_QUIET ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "signing ${FILE} failed:\n${err}")
endif()
file(RENAME "${FILE}.signed" "${FILE}")
message(STATUS "signed ${FILE}")
