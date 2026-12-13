/*
 * failure.c
 *
 * How a session fails, and what it says then (msf_session_error).
 *
 * The first failure is kept: its status, and a sentence of what it is of ("out of memory
 * (path)"). From then on the passes' workers start no more work (stopping, internal.h), and
 * analyze returns the status.
 *
 * Besides a failure, the session keeps why the last msf_session_interface found no module
 * (session->missed, interfaces.c). That is no failure: msf_session_error says it only while
 * there is none.
 *
 * This file owns session->status, session->error and session->stopping.
 */

#include "internal.h"


void session_fail_saying(struct MsfSession *session, MsfStatus status, const char *what,
                         const char *path) {
    __atomic_store_n(&session->stopping, true, __ATOMIC_RELAXED);

    bool failed_before = session->status != MSF_OK;

    if (failed_before) {
        return;
    }

    session->status = status;

    if (path != NULL && *path != '\0') {
        snprintf(session->error, sizeof session->error, "%s (%s)", what, path);
    } else {
        snprintf(session->error, sizeof session->error, "%s", what);
    }
}


void session_fail(struct MsfSession *session, MsfStatus status, const char *path) {
    session_fail_saying(session, status, status_words(status), path);
}


bool session_check_memory(struct MsfSession *session, const Owner *owner, const char *path) {
    if (owner->out_of_memory) {
        session_fail(session, MSF_ERROR_MEMORY, path);
    }

    return !owner->out_of_memory;
}


const char *status_words(MsfStatus status) {
    switch (status) {
    case MSF_OK:
        return "";
    case MSF_ERROR_MEMORY:
        return "out of memory";
    case MSF_ERROR_READ:
        return "cannot read";
    case MSF_ERROR_WRITE:
        return "cannot write";
    case MSF_ERROR_THREAD:
        return "cannot start a worker thread";
    case MSF_ERROR_USAGE:
        return "not as the API says";
    }

    return "";
}


const char *msf_session_error(const MsfSession *session) {
    return session->status == MSF_OK ? session->missed : session->error;
}
