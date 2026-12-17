/**
 * @file mgmeshlabbridge.cpp
 * @brief <MG> Mesh Lab for Claude: the local bridge (see mgmeshlabbridge.h).
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * MasterGate Viewer, based on the Firestorm Viewer and the Second Life Viewer.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "mgmeshlabbridge.h"

#include <atomic>
#include <chrono>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <random>
#include <thread>

#include "llagent.h"
#include "llagentcamera.h"
#include "llapp.h"
#include "llapr.h"
#include "apr_network_io.h"
#include "apr_pools.h"
#include "llbase64.h"
#include "llcallbacklist.h"
#include "lldir.h"
#include "llfile.h"
#include "llfloaterreg.h"
#include "llimagejpeg.h"
#include "llsdjson.h"
#include "llsdutil.h"
#include "llstartup.h"
#include "llviewercontrol.h"
#include "llversioninfo.h"
#include "llviewercamera.h"
#include "llviewerwindow.h"
#include "llwindow.h"
#include "mgphonemeshlab.h"

extern U32 gFrameCount;   // llappviewer.cpp

namespace
{
    const int PROTOCOL = 1;
    const size_t MAX_BODY = 1024 * 1024;     // requests are commands, never pictures
    const int JOB_SECONDS = 90;              // a request the main thread did not answer by then fails

    // a request, handed from the listener to the main thread
    struct Job
    {
        std::string cmd;
        LLSD args;
        std::promise<LLSD> done;
        bool answered = false;
        // look: the pictures are taken over several frames
        int phase = 0;
        size_t view = 0;
        U32 frame0 = 0;
        F64 t0 = 0.0;
        LLSD views, images;
        LLVector3d camPos, camFocus;
        F32 fov0 = 0.f;   // the resident's camera angle (a photo-angle view changes it)
        void answer(const LLSD& r) { if (!answered) { answered = true; done.set_value(r); } }
    };

    std::mutex sMx;
    std::deque<std::shared_ptr<Job>> sQueue;    // guarded by sMx
    std::shared_ptr<Job> sCur;                  // main thread only
    std::atomic<U32> sGen{ 0 };                 // the listener of an older generation stops
    std::atomic<bool> sThreadLive{ false };
    bool sOn = false;                           // main thread: a listener runs
    bool sSnap = false;
    F64 sLastUse = -1e9;
    std::string sFile;
    bool sHooked = false;

    LLSD fail(const std::string& why) { return LLSD().with("ok", false).with("error", why); }

    std::string randomToken()
    {
        std::random_device rd;   // the OS's random source
        static const char* hex = "0123456789abcdef";
        std::string t;
        for (int i = 0; i < 32; ++i) t += hex[rd() & 15];
        return t;
    }

    // ------------------------------------------------------------------ the listener (its own thread)
    bool sendAll(apr_socket_t* s, const std::string& data)
    {
        size_t off = 0;
        while (off < data.size())
        {
            apr_size_t n = data.size() - off;
            if (apr_socket_send(s, data.data() + off, &n) != APR_SUCCESS || n == 0) return false;
            off += n;
        }
        return true;
    }

    void reply(apr_socket_t* s, int code, const std::string& body)
    {
        const char* what = code == 200 ? "OK" : code == 400 ? "Bad Request" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : code == 413 ? "Payload Too Large" : "Gateway Timeout";
        std::string h = llformat("HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\nCache-Control: no-store\r\n\r\n",
                                 code, what, (int)body.size());
        sendAll(s, h + body);
    }

    std::string lower(std::string s) { LLStringUtil::toLower(s); return s; }

    void serve(apr_socket_t* c, const std::string& token, U32 port)
    {
        apr_socket_timeout_set(c, 5 * 1000 * 1000);
        std::string in;
        size_t headEnd = std::string::npos;
        char buf[8192];
        while (headEnd == std::string::npos)
        {
            apr_size_t n = sizeof(buf);
            if (apr_socket_recv(c, buf, &n) != APR_SUCCESS || n == 0) return;
            in.append(buf, n);
            headEnd = in.find("\r\n\r\n");
            if (headEnd == std::string::npos && in.size() > 32768) { reply(c, 400, "{\"ok\":false,\"error\":\"headers\"}"); return; }
        }
        // the request line and the headers
        std::map<std::string, std::string> hd;
        std::string line0;
        {
            size_t p = 0;
            bool first = true;
            while (p < headEnd)
            {
                size_t e = in.find("\r\n", p);
                if (e == std::string::npos || e > headEnd) e = headEnd;
                const std::string l = in.substr(p, e - p);
                p = e + 2;
                if (first) { line0 = l; first = false; continue; }
                const size_t colon = l.find(':');
                if (colon == std::string::npos) continue;
                std::string v = l.substr(colon + 1);
                LLStringUtil::trim(v);
                hd[lower(l.substr(0, colon))] = v;
            }
        }
        // only a local program with the token: no web page (Origin), no other host name (DNS rebinding)
        const std::string host = lower(hd["host"]);
        const std::string port_s = llformat(":%u", port);
        if (hd.count("origin") || (host != "127.0.0.1" + port_s && host != "localhost" + port_s))
        {
            reply(c, 403, "{\"ok\":false,\"error\":\"forbidden\"}");
            return;
        }
        if (hd["x-mgml-token"] != token)
        {
            reply(c, 403, "{\"ok\":false,\"error\":\"token\"}");
            return;
        }
        if (line0.rfind("POST /rpc ", 0) != 0)
        {
            reply(c, 404, "{\"ok\":false,\"error\":\"POST /rpc\"}");
            return;
        }
        const size_t len = (size_t)atol(hd["content-length"].c_str());
        if (len > MAX_BODY) { reply(c, 413, "{\"ok\":false,\"error\":\"too_big\"}"); return; }
        std::string body = in.substr(headEnd + 4);
        while (body.size() < len)
        {
            apr_size_t n = sizeof(buf);
            if (apr_socket_recv(c, buf, &n) != APR_SUCCESS || n == 0) return;
            body.append(buf, n);
        }
        body.resize(len);
        boost::system::error_code ec;
        const boost::json::value jv = boost::json::parse(body, ec);
        if (ec || !jv.is_object()) { reply(c, 400, "{\"ok\":false,\"error\":\"json\"}"); return; }
        const LLSD req = LlsdFromJson(jv);
        auto job = std::make_shared<Job>();
        job->cmd = req["cmd"].asString();
        job->args = req["args"].isMap() ? req["args"] : LLSD::emptyMap();
        std::future<LLSD> f = job->done.get_future();
        {
            std::lock_guard<std::mutex> lk(sMx);
            sQueue.push_back(job);
        }
        if (f.wait_for(std::chrono::seconds(JOB_SECONDS)) != std::future_status::ready)
        {
            reply(c, 504, "{\"ok\":false,\"error\":\"the viewer is busy (no answer)\"}");
            return;
        }
        reply(c, 200, boost::json::serialize(LlsdToJson(f.get())));
    }

    void listenLoop(apr_pool_t* pool, apr_socket_t* sock, std::string token, U32 port, U32 gen)
    {
        while (sGen.load() == gen)
        {
            apr_pool_t* cp = nullptr;
            apr_pool_create(&cp, pool);
            apr_socket_t* c = nullptr;
            const apr_status_t st = apr_socket_accept(&c, sock, cp);
            if (st == APR_SUCCESS && c)
            {
                if (sGen.load() == gen) serve(c, token, port);
                apr_socket_close(c);
            }
            else if (!APR_STATUS_IS_TIMEUP(st) && !APR_STATUS_IS_EAGAIN(st))
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));   // never spin on an error
            }
            apr_pool_destroy(cp);
        }
        apr_socket_close(sock);
        apr_pool_destroy(pool);
        sThreadLive = false;
    }

    // ------------------------------------------------------------------ the main thread
    bool loggedIn() { return LLStartUp::getStartupState() == STATE_STARTED; }

    bool ensureOpen()
    {
        if (!MGPhoneMeshLab::isOpen())
        {
            // the resident sees what Claude does: the MG Phone on Mesh Lab (left alone when it is
            // already open on another app), and the lab itself at once
            if (!LLFloaterReg::instanceVisible("mg_phone"))
                LLFloaterReg::showInstance("mg_phone", LLSD().with("dest", "com.mastergate.meshlab"), false);
            MGPhoneMeshLab::runCommand("mlab_open", LLSD());
        }
        return MGPhoneMeshLab::isOpen();
    }

    LLSD scene() { return MGPhoneMeshLab::runCommand("mlab_ai", LLSD().with("do", "scene")); }

    // one picture of the 3D view, JPEG in base64
    bool shoot(S32 width, std::string& out)
    {
        const S32 ww = llmax(1, gViewerWindow->getWorldViewWidthRaw()), wh = llmax(1, gViewerWindow->getWorldViewHeightRaw());
        const S32 w = llclamp(width, 256, 1280);
        const S32 h = llclamp((S32)((F32)w * (F32)wh / (F32)ww), 144, 1280);
        LLPointer<LLImageRaw> raw = new LLImageRaw;
        const ECursorType cursor = gViewerWindow->getWindow() ? gViewerWindow->getWindow()->getCursor() : UI_CURSOR_ARROW;
        sSnap = true;
        const bool ok = gViewerWindow->rawSnapshot(raw, w, h, false, false, false /*ui*/, false /*hud*/, false, false, false);
        sSnap = false;
        gViewerWindow->setCursor(cursor);
        if (!ok || !raw->getData()) return false;
        LLPointer<LLImageJPEG> jpeg = new LLImageJPEG(85);
        if (!jpeg->encode(raw, 0.f)) return false;
        out = LLBase64::encode(jpeg->getData(), jpeg->getDataSize());
        return true;
    }

    // look: frame, wait for the scene to settle, shoot; for each view; then the camera comes back
    bool stepLook(Job& j)
    {
        const F64 now = LLTimer::getTotalSeconds();
        if (j.phase == 0)
        {
            if (!ensureOpen()) { j.answer(fail("closed")); return true; }
            j.views = LLSD::emptyArray();
            // a named side, or where a photo was taken from {azimuth, elevation, fov, distance, target, name}
            for (const LLSD& v : llsd::inArray(j.args["views"])) if ((v.isString() || v.isMap()) && j.views.size() < 6) j.views.append(v);
            if (j.views.size() == 0) j.views.append("iso");
            j.camPos = gAgentCamera.getCameraPositionGlobal();
            j.camFocus = gAgentCamera.getFocusGlobal();
            j.fov0 = LLViewerCamera::getInstance()->getDefaultFOV();
            j.images = LLSD::emptyArray();
            j.view = 0;
            j.phase = 1;
        }
        if (j.phase == 1)
        {
            const LLSD& vv = j.views[(S32)j.view];
            LLSD a = LLSD().with("do", "frame").with("view", vv.isMap() ? std::string("camera") : vv.asString());
            if (vv.isMap()) a["camera"] = vv;
            if (j.args.has("object")) a["object"] = j.args["object"];
            const LLSD r = MGPhoneMeshLab::runCommand("mlab_ai", a);
            if (!r["ok"].asBoolean()) { j.answer(r); j.phase = 3; }
            else { j.frame0 = gFrameCount; j.t0 = now; j.phase = 2; }
            return false;
        }
        if (j.phase == 2)
        {
            if (gFrameCount - j.frame0 < 8 || now - j.t0 < 0.8) return false;   // the camera moved: textures and LODs catch up
            std::string data;
            const LLSD& vv = j.views[(S32)j.view];
            const std::string view = !vv.isMap() ? vv.asString() : vv.has("name") ? vv["name"].asString()
                                   : llformat("camera azimuth %.0f elevation %.0f", vv["azimuth"].asReal(), vv.has("elevation") ? vv["elevation"].asReal() : 15.0);
            if (shoot(j.args.has("width") ? (S32)j.args["width"].asInteger() : 768, data))
                j.images.append(LLSD().with("view", view).with("mime", "image/jpeg").with("data", data));
            else
                j.images.append(LLSD().with("view", view).with("error", "snapshot failed"));
            if (++j.view < (size_t)j.views.size()) { j.phase = 1; return false; }
            j.answer(LLSD().with("ok", true).with("images", j.images));
            j.phase = 3;
        }
        // the resident's camera back where it was, with its own angle
        gAgentCamera.setCameraPosAndFocusGlobal(j.camPos, j.camFocus, LLUUID::null);
        if (j.fov0 > 0.f) LLViewerCamera::getInstance()->setDefaultFOV(j.fov0);
        return true;
    }

    // a request; true = finished
    bool step(Job& j)
    {
        sLastUse = LLTimer::getTotalSeconds();
        const std::string& c = j.cmd;
        if (c == "hello")
        {
            j.answer(LLSD().with("ok", true).with("protocol", PROTOCOL).with("viewer", LLVersionInfo::instance().getChannelAndVersion())
                           .with("loggedIn", loggedIn()).with("open", MGPhoneMeshLab::isOpen())
                           .with("features", MGPhoneMeshLab::features()));
            return true;
        }
        if (!loggedIn()) { j.answer(fail("not_logged_in: log in to Second Life in the MasterGate Viewer first")); return true; }
        if (c == "look") return stepLook(j);
        if (!ensureOpen()) { j.answer(fail("closed")); return true; }
        if (c == "ai")
        {
            j.answer(MGPhoneMeshLab::runCommand("mlab_ai", j.args));
            return true;
        }
        if (c == "undo")
        {
            const bool redo = j.args["redo"].asBoolean();
            const S32 steps = llclamp(j.args.has("steps") ? (S32)j.args["steps"].asInteger() : 1, 1, 50);
            S32 n = 0;
            while (n < steps && MGPhoneMeshLab::runCommand(redo ? "mlab_redo" : "mlab_undo", LLSD())["ok"].asBoolean()) ++n;
            LLSD r = scene();
            r["undone"] = redo ? 0 : n;
            r["redone"] = redo ? n : 0;
            j.answer(r);
            return true;
        }
        if (c == "project")
        {
            const std::string a = j.args["action"].asString();
            const std::string name = j.args["name"].asString();
            LLSD r;
            if (a == "new") r = MGPhoneMeshLab::runCommand("mlab_new", LLSD().with("name", name));
            else if (a == "save") r = MGPhoneMeshLab::runCommand("mlab_projects", LLSD().with("what", "save").with("name", name));
            else if (a == "open") r = MGPhoneMeshLab::runCommand("mlab_projects", LLSD().with("what", "load").with("name", name));
            else if (a == "list") { j.answer(MGPhoneMeshLab::runCommand("mlab_projects", LLSD().with("what", "list"))); return true; }
            else { j.answer(fail("action must be new, save, open or list")); return true; }
            if (r.has("ok") && !r["ok"].asBoolean()) { j.answer(r); return true; }
            j.answer(scene());
            return true;
        }
        j.answer(fail("unknown cmd " + c));
        return true;
    }

    void failAll(const std::string& why)
    {
        if (sCur) { sCur->answer(fail(why)); sCur.reset(); }
        std::lock_guard<std::mutex> lk(sMx);
        for (auto& j : sQueue) j->answer(fail(why));
        sQueue.clear();
    }

    // every frame while the bridge is on
    bool pump(U32 gen)
    {
        if (sGen.load() != gen) return true;
        // Claude drives the lab: it stays open, and runs its idle work with the phone closed
        if (MGPhoneMeshLab::isOpen() && LLTimer::getTotalSeconds() - sLastUse < 120.0)
        {
            MGPhoneMeshLab::keepAlive();
            MGPhoneMeshLab::idle();
        }
        if (!sCur)
        {
            std::lock_guard<std::mutex> lk(sMx);
            if (!sQueue.empty()) { sCur = sQueue.front(); sQueue.pop_front(); }
        }
        if (sCur)
        {
            bool fin = true;
            try { fin = step(*sCur); }
            catch (const std::exception& e)
            {
                LL_WARNS("MeshLab") << "Claude bridge: " << sCur->cmd << " failed: " << e.what() << LL_ENDL;
                sCur->answer(fail(std::string("failed: ") + e.what()));
                fin = true;
            }
            if (fin) { sCur->answer(fail("no answer")); sCur.reset(); }
        }
        return false;
    }

    void stop()
    {
        if (!sOn) return;
        sOn = false;
        ++sGen;
        failAll("the bridge was turned off");
        if (!sFile.empty()) LLFile::remove(sFile);
        LL_INFOS("MeshLab") << "Claude bridge off" << LL_ENDL;
    }

    void start()
    {
        if (sOn) return;
        apr_pool_t* pool = nullptr;
        if (apr_pool_create(&pool, nullptr) != APR_SUCCESS) return;
        apr_sockaddr_t* sa = nullptr;
        apr_socket_t* sock = nullptr;
        apr_sockaddr_t* local = nullptr;
        if (apr_sockaddr_info_get(&sa, "127.0.0.1", APR_INET, 0, 0, pool) != APR_SUCCESS
            || apr_socket_create(&sock, APR_INET, SOCK_STREAM, APR_PROTO_TCP, pool) != APR_SUCCESS
            || apr_socket_bind(sock, sa) != APR_SUCCESS
            || apr_socket_listen(sock, 8) != APR_SUCCESS
            || apr_socket_addr_get(&local, APR_LOCAL, sock) != APR_SUCCESS || !local)
        {
            LL_WARNS("MeshLab") << "Claude bridge: could not listen on 127.0.0.1" << LL_ENDL;
            if (sock) apr_socket_close(sock);
            apr_pool_destroy(pool);
            return;
        }
        apr_socket_timeout_set(sock, 500 * 1000);   // the thread looks at sGen twice a second
        const U32 port = (U32)local->port;
        const std::string token = randomToken();
        // the file the MCP server reads (the resident's own user folder)
        sFile = gDirUtilp->add(gDirUtilp->getOSUserAppDir(), "mg_claude_bridge.json");
        LLSD info = LLSD().with("protocol", PROTOCOL).with("port", (S32)port).with("token", token)
                          .with("pid", (S32)LLApp::getPid()).with("viewer", LLVersionInfo::instance().getChannelAndVersion());
        llofstream out(sFile.c_str(), std::ios::out | std::ios::trunc);
        if (!out.is_open())
        {
            LL_WARNS("MeshLab") << "Claude bridge: could not write " << sFile << LL_ENDL;
            apr_socket_close(sock);
            apr_pool_destroy(pool);
            return;
        }
        out << boost::json::serialize(LlsdToJson(info));
        out.close();
        const U32 gen = ++sGen;
        sOn = true;
        sThreadLive = true;
        std::thread(listenLoop, pool, sock, token, port, gen).detach();   // ends by itself when sGen moves on
        doOnIdleRepeating([gen]() { return pump(gen); });
        LL_INFOS("MeshLab") << "Claude bridge on 127.0.0.1:" << port << LL_ENDL;
    }

    void follow()
    {
        if (gSavedSettings.getBOOL("MGMeshLabClaude")) start();
        else stop();
    }
}

namespace MGMeshLabBridge
{
    void onLogin()
    {
        if (!sHooked)
        {
            sHooked = true;
            // an install whose app_settings predate the setting: it exists all the same, on
            if (!gSavedSettings.controlExists("MGMeshLabClaude"))
                gSavedSettings.declareBOOL("MGMeshLabClaude", true, "MasterGate: let your own Claude build in Mesh Lab (127.0.0.1 + token).");
            if (LLControlVariable* v = gSavedSettings.getControl("MGMeshLabClaude"))
                v->getSignal()->connect([](LLControlVariable*, const LLSD&, const LLSD&) { follow(); });
        }
        follow();
    }

    void cleanup()
    {
        stop();
        // the listener uses APR: it is gone before APR is
        for (int i = 0; i < 30 && sThreadLive.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    bool snapshotting() { return sSnap; }
}
