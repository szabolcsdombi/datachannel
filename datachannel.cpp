#include <Python.h>

#include <time.h>

#include <atomic>

#include "rtc/rtc.h"

#ifdef _WIN32
#include <windows.h>
#define sleep_ms(ms) Sleep(ms)
#else
#include <unistd.h>
#define sleep_ms(ms) usleep((ms) * 1000)
#endif

enum State {CONNECTING, OPEN, CLOSED};

const char * state_names[] = {"connecting", "open", "closed"};

struct Peer {
    PyObject_HEAD
    int pc;
    int dc[3];
    std::atomic<int> opened;
    std::atomic<int> state;
    std::atomic<bool> gathered;
    bool sdp_taken;
    PyObject * remote;
    time_t next_punch;
    int punches;
};

struct ModuleState {
    PyObject * helper;
    PyTypeObject * Peer_type;
    char stun[256];
};

void gathering_callback(int pc, rtcGatheringState state, void * ptr) {
    if (state != RTC_GATHERING_COMPLETE) {
        return;
    }
    ((Peer *)ptr)->gathered = true;
}

void state_callback(int pc, rtcState state, void * ptr) {
    if (state < RTC_FAILED) {
        return;
    }
    ((Peer *)ptr)->state = CLOSED;
}

void open_callback(int dc, void * ptr) {
    Peer * self = (Peer *)ptr;
    if (++self->opened < 3) {
        return;
    }
    self->state = OPEN;
}

void closed_callback(int dc, void * ptr) {
    ((Peer *)ptr)->state = CLOSED;
}

void discard_callback(int id, const char * message, int size, void * ptr) {
}

int set_remote(Peer * self, const char * sdp, const char * type) {
    PyObject * remote = PyBytes_FromString(sdp);
    char * end = strstr(PyBytes_AsString(remote), "a=end-of-candidates");
    if (end) {
        *end = 0;
    }
    if (rtcSetRemoteDescription(self->pc, PyBytes_AsString(remote), type) < 0) {
        Py_DECREF(remote);
        PyErr_SetString(PyExc_ValueError, "invalid sdp");
        return -1;
    }
    self->remote = remote;
    self->next_punch = time(NULL) + 5;
    return 0;
}

void punch(Peer * self) {
    if (!self->remote || self->state != CONNECTING || self->punches == 24 || time(NULL) < self->next_punch) {
        return;
    }
    self->next_punch = time(NULL) + 5;
    self->punches += 1;
    const char * line = PyBytes_AS_STRING(self->remote);
    while ((line = strstr(line, "a=candidate:"))) {
        line += strcspn(line, " \r\n");
        char candidate[256];
        snprintf(candidate, sizeof(candidate), "candidate:%d%.*s", 1000 + self->punches, (int)strcspn(line, "\r\n"), line);
        rtcAddRemoteCandidate(self->pc, candidate, NULL);
    }
}

int create_channel(Peer * self, int stream, bool reliable) {
    rtcDataChannelInit init = {};
    init.reliability.unordered = !reliable;
    init.reliability.unreliable = !reliable;
    init.negotiated = true;
    init.manualStream = true;
    init.stream = stream;
    int dc = rtcCreateDataChannelEx(self->pc, "", &init);
    rtcSetUserPointer(dc, self);
    rtcSetOpenCallback(dc, open_callback);
    rtcSetClosedCallback(dc, closed_callback);
    return dc;
}

PyObject * meth_init(PyObject * self, PyObject * args, PyObject * kwargs) {
    const char * keywords[] = {"stun", NULL};
    const char * stun = "stun:stun.l.google.com:19302";
    if (!PyArg_ParseTupleAndKeywords(args, kwargs, "|s", (char **)keywords, &stun)) {
        return NULL;
    }
    ModuleState * state = (ModuleState *)PyModule_GetState(self);
    if (strlen(stun) >= sizeof(state->stun)) {
        PyErr_SetString(PyExc_ValueError, "stun too long");
        return NULL;
    }
    strcpy(state->stun, stun);
    rtcPreload();
    Py_RETURN_NONE;
}

PyObject * meth_encode(PyObject * self, PyObject * sdp) {
    ModuleState * state = (ModuleState *)PyModule_GetState(self);
    return PyObject_CallMethod(state->helper, "encode", "(O)", sdp);
}

PyObject * meth_decode(PyObject * self, PyObject * code) {
    ModuleState * state = (ModuleState *)PyModule_GetState(self);
    return PyObject_CallMethod(state->helper, "decode", "(O)", code);
}

PyObject * meth_logger(PyObject * self, PyObject * args, PyObject * kwargs) {
    const char * keywords[] = {"level", NULL};
    int level = RTC_LOG_INFO;
    if (!PyArg_ParseTupleAndKeywords(args, kwargs, "|i", (char **)keywords, &level)) {
        return NULL;
    }
    rtcInitLogger((rtcLogLevel)level, NULL);
    Py_RETURN_NONE;
}

PyObject * meth_peer(PyObject * self, PyObject * args, PyObject * kwargs) {
    const char * keywords[] = {"sdp", NULL};
    const char * sdp = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kwargs, "|y", (char **)keywords, &sdp)) {
        return NULL;
    }

    ModuleState * state = (ModuleState *)PyModule_GetState(self);
    Peer * res = PyObject_New(Peer, state->Peer_type);
    res->pc = -1;
    res->dc[0] = -1;
    res->dc[1] = -1;
    res->dc[2] = -1;
    res->opened = 0;
    res->state = CONNECTING;
    res->gathered = false;
    res->sdp_taken = false;
    res->remote = NULL;
    res->punches = 0;

    const char * ice_servers[] = {state->stun};
    rtcConfiguration config = {};
    config.iceServers = ice_servers;
    config.iceServersCount = 1;
    res->pc = rtcCreatePeerConnection(&config);
    if (res->pc < 0) {
        Py_DECREF(res);
        PyErr_SetString(PyExc_ValueError, "invalid stun server");
        return NULL;
    }
    rtcSetUserPointer(res->pc, res);
    rtcSetGatheringStateChangeCallback(res->pc, gathering_callback);
    rtcSetStateChangeCallback(res->pc, state_callback);

    if (sdp && set_remote(res, sdp, "offer") < 0) {
        Py_DECREF(res);
        return NULL;
    }

    res->dc[0] = create_channel(res, 0, true);
    res->dc[1] = create_channel(res, 1, false);
    res->dc[2] = create_channel(res, 2, true);
    return (PyObject *)res;
}

PyObject * Peer_meth_wait(Peer * self, PyObject * args) {
    bool sdp_taken = self->sdp_taken;
    Py_BEGIN_ALLOW_THREADS
    while (!sdp_taken && !self->gathered && self->state != CLOSED) {
        sleep_ms(1);
    }
    while (sdp_taken && self->state == CONNECTING) {
        punch(self);
        sleep_ms(1);
    }
    Py_END_ALLOW_THREADS
    Py_RETURN_NONE;
}

PyObject * Peer_meth_sdp(Peer * self, PyObject * args) {
    if (!self->gathered || self->pc < 0) {
        Py_RETURN_NONE;
    }
    self->sdp_taken = true;
    int size = rtcGetLocalDescription(self->pc, NULL, 0);
    PyObject * res = PyBytes_FromStringAndSize(NULL, size - 1);
    rtcGetLocalDescription(self->pc, PyBytes_AsString(res), size);
    return res;
}

PyObject * Peer_meth_connect(Peer * self, PyObject * args) {
    const char * sdp;
    if (!PyArg_ParseTuple(args, "y", &sdp)) {
        return NULL;
    }
    if (set_remote(self, sdp, "answer") < 0) {
        return NULL;
    }
    Py_RETURN_NONE;
}

PyObject * Peer_meth_state(Peer * self, PyObject * args) {
    punch(self);
    return PyUnicode_FromString(state_names[self->state]);
}

PyObject * Peer_meth_buffered(Peer * self, PyObject * args, PyObject * kwargs) {
    const char * keywords[] = {"channel", NULL};
    int channel = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwargs, "|i", (char **)keywords, &channel)) {
        return NULL;
    }
    if ((unsigned)channel > 2) {
        PyErr_SetString(PyExc_IndexError, "channel must be 0, 1 or 2");
        return NULL;
    }
    return PyLong_FromLong(rtcGetBufferedAmount(self->dc[channel]));
}

PyObject * Peer_meth_recv(Peer * self, PyObject * args, PyObject * kwargs) {
    const char * keywords[] = {"channel", NULL};
    int channel = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwargs, "|i", (char **)keywords, &channel)) {
        return NULL;
    }
    if ((unsigned)channel > 2) {
        PyErr_SetString(PyExc_IndexError, "channel must be 0, 1 or 2");
        return NULL;
    }
    int dc = self->dc[channel];
    int size = 0;
    if (rtcReceiveMessage(dc, NULL, &size) < 0) {
        Py_RETURN_NONE;
    }
    PyObject * res = PyBytes_FromStringAndSize(NULL, size < 0 ? -size - 1 : size);
    rtcReceiveMessage(dc, PyBytes_AsString(res), &size);
    return res;
}

PyObject * Peer_meth_send(Peer * self, PyObject * args, PyObject * kwargs) {
    const char * keywords[] = {"data", "channel", NULL};
    Py_buffer data;
    int channel = 0;
    if (self->state != OPEN) {
        PyErr_SetString(PyExc_ConnectionError, "peer not open");
        return NULL;
    }
    if (!PyArg_ParseTupleAndKeywords(args, kwargs, "y*|i", (char **)keywords, &data, &channel)) {
        return NULL;
    }
    if ((unsigned)channel > 2) {
        PyBuffer_Release(&data);
        PyErr_SetString(PyExc_IndexError, "channel must be 0, 1 or 2");
        return NULL;
    }
    if (data.len > 262144) {
        PyBuffer_Release(&data);
        PyErr_SetString(PyExc_ValueError, "message larger than 256 KiB");
        return NULL;
    }
    rtcSendMessage(self->dc[channel], (const char *)data.buf, (int)data.len);
    PyBuffer_Release(&data);
    Py_RETURN_NONE;
}

PyObject * Peer_meth_close(Peer * self, PyObject * args) {
    if (self->pc < 0) {
        Py_RETURN_NONE;
    }
    for (int i = 0; i < 3; ++i) {
        rtcSetMessageCallback(self->dc[i], discard_callback);
    }
    rtcDeletePeerConnection(self->pc);
    for (int i = 0; i < 3; ++i) {
        rtcDeleteDataChannel(self->dc[i]);
        self->dc[i] = -1;
    }
    self->pc = -1;
    self->state = CLOSED;
    Py_RETURN_NONE;
}

void Peer_dealloc(Peer * self) {
    Py_XDECREF(Peer_meth_close(self, NULL));
    Py_XDECREF(self->remote);
    PyTypeObject * type = Py_TYPE(self);
    PyObject_Free(self);
    Py_DECREF(type);
}

PyMethodDef Peer_methods[] = {
    {"wait", (PyCFunction)Peer_meth_wait, METH_NOARGS},
    {"sdp", (PyCFunction)Peer_meth_sdp, METH_NOARGS},
    {"connect", (PyCFunction)Peer_meth_connect, METH_VARARGS},
    {"state", (PyCFunction)Peer_meth_state, METH_NOARGS},
    {"buffered", (PyCFunction)Peer_meth_buffered, METH_VARARGS | METH_KEYWORDS},
    {"recv", (PyCFunction)Peer_meth_recv, METH_VARARGS | METH_KEYWORDS},
    {"send", (PyCFunction)Peer_meth_send, METH_VARARGS | METH_KEYWORDS},
    {"close", (PyCFunction)Peer_meth_close, METH_NOARGS},
    {},
};

PyType_Slot Peer_slots[] = {
    {Py_tp_methods, Peer_methods},
    {Py_tp_dealloc, (void *)Peer_dealloc},
    {},
};

PyType_Spec Peer_spec = {"datachannel.Peer", sizeof(Peer), 0, Py_TPFLAGS_DEFAULT, Peer_slots};

PyMethodDef module_methods[] = {
    {"init", (PyCFunction)meth_init, METH_VARARGS | METH_KEYWORDS},
    {"logger", (PyCFunction)meth_logger, METH_VARARGS | METH_KEYWORDS},
    {"peer", (PyCFunction)meth_peer, METH_VARARGS | METH_KEYWORDS},
    {"encode", (PyCFunction)meth_encode, METH_O},
    {"decode", (PyCFunction)meth_decode, METH_O},
    {},
};

int module_exec(PyObject * self) {
    ModuleState * state = (ModuleState *)PyModule_GetState(self);
    strcpy(state->stun, "stun:stun.l.google.com:19302");
    state->helper = PyImport_ImportModule("_datachannel");
    if (!state->helper) {
        return -1;
    }
    state->Peer_type = (PyTypeObject *)PyType_FromModuleAndSpec(self, &Peer_spec, NULL);
    if (!state->Peer_type) {
        return -1;
    }
    return 0;
}

PyModuleDef_Slot module_slots[] = {
    {Py_mod_exec, (void *)module_exec},
#if PY_VERSION_HEX >= 0x030D0000
    {Py_mod_multiple_interpreters, Py_MOD_PER_INTERPRETER_GIL_SUPPORTED},
    {Py_mod_gil, Py_MOD_GIL_NOT_USED},
#elif PY_VERSION_HEX >= 0x030C0000
    {Py_mod_multiple_interpreters, Py_MOD_PER_INTERPRETER_GIL_SUPPORTED},
#endif
    {},
};

int module_traverse(PyObject * self, visitproc visit, void * arg) {
    ModuleState * state = (ModuleState *)PyModule_GetState(self);
    Py_VISIT(state->helper);
    Py_VISIT(state->Peer_type);
    return 0;
}

int module_clear(PyObject * self) {
    ModuleState * state = (ModuleState *)PyModule_GetState(self);
    Py_CLEAR(state->helper);
    Py_CLEAR(state->Peer_type);
    return 0;
}

void module_free(void * self) {
    module_clear((PyObject *)self);
}

PyModuleDef module_def = {
    PyModuleDef_HEAD_INIT, "datachannel", NULL, sizeof(ModuleState), module_methods, module_slots,
    module_traverse, module_clear, module_free,
};

extern "C" PyObject * PyInit_datachannel() {
    return PyModuleDef_Init(&module_def);
}
