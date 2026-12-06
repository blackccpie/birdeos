#include "eospp.h"
#include "gui.h"

#include "log.h"

#include <chrono>
#include <jpeglib.h>
#include <jerror.h>
#include <thread>

#define cimg_plugin <plugins/jpeg_buffer.h>
#include <CImg.h>

using namespace cimg_library;

std::mutex eospp::m_mutex;
std::condition_variable eospp::m_output_device_condition;
bool eospp::m_output_device_set = false;

EdsError eospp::handle_object_event(EdsObjectEvent event, EdsBaseRef object, EdsVoid* context)
{
    birdeos::log("object changed event!");

    // Object must be released
	if(object)
	{
		EdsRelease(object);
	}    

	return EDS_ERR_OK;
}

EdsError eospp::handle_property_event(EdsPropertyEvent event, EdsPropertyID property, EdsUInt32 inParam, EdsVoid* context)
{
	if (event == kEdsPropertyEvent_PropertyChanged)
	{
        //std::cout << "property event!" << std::endl;

		if (property == kEdsPropID_Evf_OutputDevice)
		{
            birdeos::log("output device event!");

            {
                std::unique_lock<std::mutex> lock( m_mutex );
                m_output_device_set = true;
            }

			m_output_device_condition.notify_all();
		}
	}
	else if (event == kEdsPropertyEvent_PropertyDescChanged)
	{
        // TODO
	}
	return EDS_ERR_OK;
}

EdsError eospp::handle_state_event(EdsStateEvent event, EdsUInt32 parameter, EdsVoid* context)
{
	// keep the camera awake while the live view runs
	if(event == kEdsStateEvent_WillSoonShutDown && context)
	{
		auto* self = static_cast<eospp*>(context);
		EdsSendCommand(self->m_camera, kEdsCameraCommand_ExtendShutDownTimer, 0);
	}
	(void)parameter;
	return EDS_ERR_OK;
}

eospp::~eospp()
{
    stop_live();

    if(m_camera)
    {
        EdsCloseSession(m_camera);
        m_camera = nullptr;
    }

    if(m_sdk_initialized)
    {
        EdsTerminateSDK();
    }
}

bool eospp::init()
{
    // Initialize SDK
	EdsError err = EdsInitializeSDK();
	if (err == EDS_ERR_OK)
    {
        m_sdk_initialized = true;
        birdeos::log("EDSDK loaded successfully");
    }
    else
    {
        birdeos::log("cannot load EDSDK, error: " + std::to_string(err), true);
        return false;
    }

    return true;
}

bool eospp::detect_camera()
{
    EdsCameraListRef list = nullptr;
    EdsError err = EdsGetCameraList(&list);

    if(err != EDS_ERR_OK || !list)
    {
        birdeos::log("cannot list cameras, error: " + std::to_string(err), true);
        return false;
    }

    EdsUInt32 count = 0;
    err = EdsGetChildCount( list, &count );

    if(err != EDS_ERR_OK)
    {
        birdeos::log("cannot get camera count, error: " + std::to_string(err), true);
        EdsRelease(list);
        return false;
    }

    birdeos::log("detected #" + std::to_string(count) + " cameras");

    if(count == 0)
    {
        EdsRelease(list);
        return false;
    }

    // get first camera retrieved
	err = EdsGetChildAtIndex(list, 0, &m_camera);

    bool status = true;

    if(err != EDS_ERR_OK)
    {
        birdeos::log("cannot retrieve first camera, error: " + std::to_string(err), true);
        status = false;
    }

    EdsRelease(list);

    return status;
}

bool eospp::start_live(gui& window)
{
    // set event handler
	EdsError err = EdsSetObjectEventHandler(m_camera, kEdsObjectEvent_All, eospp::handle_object_event, nullptr);

	// set event handler
	if(err == EDS_ERR_OK)
    {
        err = EdsSetPropertyEventHandler(m_camera, kEdsPropertyEvent_All, eospp::handle_property_event, nullptr);
    }

	// set event handler; `this` as context so the handler can extend the shutdown timer
	if(err == EDS_ERR_OK)
    {
        err = EdsSetCameraStateEventHandler(m_camera, kEdsStateEvent_All, eospp::handle_state_event, this);
    }

	// open session with camera
	if(err == EDS_ERR_OK)
    {
        err = EdsOpenSession(m_camera);
    }

    if(err != EDS_ERR_OK)
    {
        birdeos::log("cannot start camera session, error: " + std::to_string(err), true);
        return false;
    }

    m_session_opened = true;

    // enable live view mode: some camera models (e.g. EOS R series) reject live view
    // downloads with DEVICE_BUSY until Evf_Mode is set
    EdsUInt32 evf_mode = 1;
    EdsError evf_mode_err = EdsSetPropertyData(m_camera, kEdsPropID_Evf_Mode, 0, sizeof(evf_mode), &evf_mode);

    if(evf_mode_err != EDS_ERR_OK)
    {
        birdeos::log("cannot set live view mode, error: " + std::to_string(evf_mode_err) + " (continuing)", true);
    }

    // start live view
    EdsUInt32 device = kEdsEvfOutputDevice_PC;
	err = EdsSetPropertyData(m_camera, kEdsPropID_Evf_OutputDevice, 0 , sizeof(device), &device);

    if(err != EDS_ERR_OK)
    {
        birdeos::log("cannot set live view's output device, error: " + std::to_string(err), true);
        return false;
    }

    // wait for notification. The lock is scoped to this block on purpose: EDSDK
    // delivers property events on the main thread's run loop (pumped by SDL while
    // rendering), so holding m_mutex here would make the handler deadlock against
    // itself in the live view loop below. The timeout avoids a hang if the camera
    // never sends the notification.
    {
        std::unique_lock<std::mutex> lock( m_mutex );

        if(!m_output_device_condition.wait_for(lock, std::chrono::seconds(5),
                                               [] { return m_output_device_set; }))
        {
            birdeos::log("no live view output device notification, continuing anyway", true);
        }
    }

    // create memory stream
	err = EdsCreateMemoryStream(0, &m_stream);

    if(err != EDS_ERR_OK)
    {
        birdeos::log("cannot create memory stream, error: " + std::to_string(err), true);
        return false;
    }

	// create EvfImageRef
	err = EdsCreateEvfImageRef(m_stream, &m_image);

    if(err != EDS_ERR_OK)
    {
        birdeos::log("cannot create image, error: " + std::to_string(err), true);
        return false;
    }

    int consecutive_failures = 0;
    bool first_frame_done = false;

    while(!window.closed())
    {
        // download live view image data.
        err = EdsDownloadEvfImage(m_camera, m_image);

        if(err != EDS_ERR_OK)
        {
            // OBJECT_NOTREADY / DEVICE_BUSY are normal while live view spins up, but the
            // camera needs idle time between attempts: a tight retry loop never succeeds.
            // Once frames flow, a short pause is enough to keep the preview at camera rate.
            if(err != EDS_ERR_OBJECT_NOTREADY && err != EDS_ERR_DEVICE_BUSY)
            {
                birdeos::log("cannot download image, error: " + std::to_string(err), true);
            }

            std::this_thread::sleep_for(first_frame_done ? std::chrono::milliseconds(10)
                                                         : std::chrono::milliseconds(300));

            if(++consecutive_failures >= 100)
            {
                birdeos::log("too many consecutive download failures, giving up", true);
                return false;
            }
            continue;
        }

        consecutive_failures = 0;
        first_frame_done = true;

        EdsVoid* ptr = nullptr;
        EdsUInt64 stream_len = 0;
        err = EdsGetPointer(m_stream, &ptr);

        if(err == EDS_ERR_OK)
        {
            err = EdsGetLength(m_stream, &stream_len);
        }

        if(err != EDS_ERR_OK || !ptr || stream_len == 0)
        {
            birdeos::log("cannot get live view stream data, error: " + std::to_string(err), true);
            continue;
        }

        cimg_library::CImg<std::uint8_t> image;
        image.load_jpeg_buffer(reinterpret_cast<std::uint8_t*>(ptr), static_cast<std::uint32_t>(stream_len));

        if(m_image_callback)
        {
            m_image_callback( image.data(), image.width(), image.height() );
        }

        window.render( image );
    }

    return true;
}

bool eospp::stop_live()
{
    if(m_stream)
    {
        EdsRelease(m_stream);
        m_stream = nullptr;
    }

    if(m_image)
    {
        EdsRelease(m_image);
        m_image = nullptr;
    }

    if(m_session_opened && m_camera)
    {
        EdsUInt32 device;
        EdsError err = EdsGetPropertyData(m_camera, kEdsPropID_Evf_OutputDevice, 0, sizeof(device), &device);
        // PC live view ends if the PC is disconnected from the live view image output device.
        if (err == EDS_ERR_OK)
        {
            device &= static_cast<EdsUInt32>(~kEdsEvfOutputDevice_PC);
            err = EdsSetPropertyData(m_camera, kEdsPropID_Evf_OutputDevice, 0, sizeof(device), &device);
        }
    }

    return true;
}