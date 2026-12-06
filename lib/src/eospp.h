#ifndef EOSPP_H
#define EOSPP_H

#include <EDSDK.h>
#include <EDSDKTypes.h>
#include <EDSDKErrors.h>

#include <functional>
#include <memory>
#include <mutex>

using t_image_callback = std::function<void(const std::uint8_t*, int, int)>;

class gui;

class eospp
{
public:
    ~eospp();
    bool init();
    bool detect_camera();
    bool start_live(gui& window);
    bool stop_live();

    void register_image_callback( t_image_callback image_callback)
    {
        m_image_callback = image_callback;
    }

private:
    static EdsError handle_object_event(EdsObjectEvent event, EdsBaseRef object, EdsVoid* context);
    static EdsError handle_property_event(EdsPropertyEvent event, EdsPropertyID property, EdsUInt32 inParam, EdsVoid* context);
    static EdsError handle_state_event(EdsStateEvent event, EdsUInt32 parameter, EdsVoid* context);

    static std::mutex m_mutex;
    static std::condition_variable m_output_device_condition;
    static bool m_output_device_set;

private:
    EdsCameraRef m_camera = nullptr;
    EdsStreamRef m_stream = nullptr;
    EdsEvfImageRef m_image = nullptr;
    bool m_sdk_initialized = false;
    bool m_session_opened = false;

    t_image_callback m_image_callback;
};

#endif