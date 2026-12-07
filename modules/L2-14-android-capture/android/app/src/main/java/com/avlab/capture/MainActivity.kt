package com.avlab.capture

import android.Manifest
import android.content.pm.PackageManager
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.appcompat.app.AppCompatActivity
import androidx.core.app.ActivityCompat
import java.nio.ByteBuffer

/**
 * L2-14 Android 采集与硬编（Camera2 + MediaCodec）—— 最小可运行的骨架。
 *
 * 采集-编码管线（数据流）：
 *
 *   CameraDevice ──(CaptureSession 输出)──▶ MediaCodec 输入 Surface ──▶ 编码器 ──▶ ByteBuffer(H.264)
 *                    │                                                              │
 *                    └──(可选) SurfaceView 预览                                       └──▶ MediaMuxer 落盘 / 推流
 *
 * 关键点：
 *   - 相机与编码都在后台 HandlerThread 上执行，避免阻塞主线程；
 *   - MediaCodec 使用 createInputSurface()，把相机的输出 Surface 直接当作编码器输入
 *     （即 GPU/Surface 零拷贝路径，不必手动喂 ByteBuffer）；
 *   - 每帧携带 presentationTimeUs（来自采集时间戳），用于音视频同步；
 *   - 编码完成后 drain 编码器输出，取出 SPS/PPS + 帧数据打包（此处仅打印）；
 *   - 可选：AudioRecord 采集 PCM，交给另一个 MediaCodec（audio/mp4a-latm）编码 AAC。
 *
 * 说明：本骨架逻辑完整、可读，但仅作工程结构参考，不保证真机跑通（权限/尺寸/方向需按设备微调）。
 */
class MainActivity : AppCompatActivity() {

    // 相机 / 编码相关对象（真实工程中建议封装为 CaptureController）
    private lateinit var cameraManager: CameraManager
    private var cameraDevice: CameraDevice? = null
    private var captureSession: CameraCaptureSession? = null
    private var videoEncoder: MediaCodec? = null
    private var previewSurface: Surface? = null

    // 后台线程：相机操作与编码都在此线程的 Looper 上执行
    private lateinit var cameraThread: HandlerThread
    private lateinit var cameraHandler: Handler

    // 采集参数（真实工程应从 CameraCharacteristics 选择最接近的分辨率）
    private val videoWidth = 1280
    private val videoHeight = 720
    private val frameRate = 30

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        cameraManager = getSystemService(CAMERA_SERVICE) as CameraManager

        // 启动后台线程（相机回调与编码循环都跑在它的 Looper 上）
        cameraThread = HandlerThread("camera-bg").also { it.start() }
        cameraHandler = Handler(cameraThread.looper)

        // 预览 Surface 就绪后再启动采集管线
        val surfaceView = findViewById<SurfaceView>(R.id.preview_view)
        surfaceView.holder.addCallback(object : SurfaceHolder.Callback {
            override fun surfaceCreated(holder: SurfaceHolder) {
                previewSurface = holder.surface
                startCapturePipeline()
            }

            override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = Unit
            override fun surfaceDestroyed(holder: SurfaceHolder) {
                stopCapturePipeline()
            }
        })

        ensurePermissions()
    }

    private fun ensurePermissions() {
        val needed = arrayOf(Manifest.permission.CAMERA, Manifest.permission.RECORD_AUDIO)
        val missing = needed.filter {
            ActivityCompat.checkSelfPermission(this, it) != PackageManager.PERMISSION_GRANTED
        }
        if (missing.isNotEmpty()) {
            ActivityCompat.requestPermissions(this, missing.toTypedArray(), REQ_PERM)
        }
    }

    /** 启动采集 + 硬编管线：先配置编码器拿到输入 Surface，再开相机把画面喂给编码器。 */
    private fun startCapturePipeline() {
        cameraHandler.post {
            // 步骤 1：配置 H.264 硬编码器，并用 createInputSurface() 取得输入 Surface。
            videoEncoder = configureVideoEncoder()
            val encoderInputSurface = videoEncoder!!.createInputSurface()

            // 步骤 2：打开相机（回调运行在 cameraHandler 线程）。
            openCamera(encoderInputSurface)
        }
    }

    /** 配置 MediaCodec：视频用 H.264（AVC），输入为 Surface 模式（COLOR_FormatSurface）。 */
    private fun configureVideoEncoder(): MediaCodec {
        val format = MediaFormat.createVideoFormat(MIME_TYPE, videoWidth, videoHeight).apply {
            setInteger(
                MediaFormat.KEY_COLOR_FORMAT,
                MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface
            )
            setInteger(MediaFormat.KEY_BIT_RATE, 4_000_000)
            setInteger(MediaFormat.KEY_FRAME_RATE, frameRate)
            setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1) // 关键帧间隔（秒）
        }
        val codec = MediaCodec.createEncoderByType(MIME_TYPE)
        codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)

        // 编码器输出回调：编码完成后在此取包（drainer）。
        codec.setCallback(object : MediaCodec.Callback() {
            override fun onInputBufferAvailable(codec: MediaCodec, index: Int) = Unit // Surface 输入模式不手动填充

            override fun onOutputBufferAvailable(
                codec: MediaCodec,
                index: Int,
                info: MediaCodec.BufferInfo
            ) {
                // 步骤 5：取出一帧编码结果。SPS/PPS 通常在首个 BUFFER_FLAG_CODEC_CONFIG 中。
                val buffer: ByteBuffer = codec.getOutputBuffer(index) ?: return
                if (info.size > 0) {
                    // 真实工程：写入 MediaMuxer(sampleTrack) 或推到网络；此处仅节流打印。
                    buffer.position(info.offset)
                    buffer.limit(info.offset + info.size)
                    // presentationTimeUs 即帧时间戳，用于音视频同步对齐。
                }
                codec.releaseOutputBuffer(index, false)
                if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) {
                    // 编码结束
                }
            }

            override fun onOutputFormatChanged(codec: MediaCodec, format: MediaFormat) = Unit
            override fun onError(codec: MediaCodec, e: MediaCodec.CodecException) = Unit
        })

        // 步骤 1：进入编码状态，准备好输入 Surface（必须 configure 后 start）。
        codec.start()
        return codec
    }

    private fun openCamera(encoderInputSurface: Surface) {
        val cameraId = pickBackCameraId() ?: return
        if (ActivityCompat.checkSelfPermission(this, Manifest.permission.CAMERA)
            != PackageManager.PERMISSION_GRANTED
        ) {
            return
        }
        cameraManager.openCamera(cameraId, object : CameraDevice.StateCallback() {
            override fun onOpened(device: CameraDevice) {
                cameraDevice = device
                // 步骤 3：创建采集会话，把「编码器输入 Surface」作为输出目标。
                createCaptureSession(device, encoderInputSurface)
            }

            override fun onDisconnected(device: CameraDevice) {
                device.close()
                cameraDevice = null
            }

            override fun onError(device: CameraDevice, error: Int) {
                device.close()
                cameraDevice = null
            }
        }, cameraHandler)
    }

    /** 步骤 3-4：建立 CaptureSession，将画面输出到编码器输入 Surface，并循环发送请求。 */
    private fun createCaptureSession(device: CameraDevice, encoderInputSurface: Surface) {
        val outputs = mutableListOf(encoderInputSurface)
        previewSurface?.let { outputs.add(it) } // 可选：同时输出到预览

        @Suppress("DEPRECATION")
        device.createCaptureSession(outputs, object : CameraCaptureSession.StateCallback() {
            override fun onConfigured(session: CameraCaptureSession) {
                captureSession = session
                val request = device.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply {
                    outputs.forEach { addTarget(it) }
                    set(CaptureRequest.CONTROL_MODE, CaptureRequest.CONTROL_MODE_AUTO)
                }
                // 步骤 4：循环发送采集请求，帧连续输出到编码器输入 Surface。
                session.setRepeatingRequest(request.build(), null, cameraHandler)
            }

            override fun onConfigureFailed(session: CameraCaptureSession) {
                // 真实工程应释放资源并重试
            }
        }, cameraHandler)
    }

    private fun pickBackCameraId(): String? {
        for (id in cameraManager.cameraIdList) {
            val facing = cameraManager.getCameraCharacteristics(id)
                .get(CameraCharacteristics.LENS_FACING)
            if (facing == CameraCharacteristics.LENS_FACING_BACK) return id
        }
        return cameraManager.cameraIdList.firstOrNull()
    }

    private fun stopCapturePipeline() {
        cameraHandler.post {
            captureSession?.close()
            captureSession = null
            cameraDevice?.close()
            cameraDevice = null
            videoEncoder?.stop()
            videoEncoder?.release()
            videoEncoder = null
        }
    }

    override fun onDestroy() {
        super.onDestroy()
        stopCapturePipeline()
        // 停止后台线程，避免泄漏
        cameraThread.quitSafely()
    }

    companion object {
        private const val REQ_PERM = 1001
        private const val MIME_TYPE = MediaFormat.MIMETYPE_VIDEO_AVC // "video/avc" = H.264
    }
}

// 说明：音频链路（可选）——用 AudioRecord 采集 PCM，喂给 MediaCodec(MIMETYPE_AUDIO_AAC) 编码，
// 再与上面的视频轨一起写入 MediaMuxer。为避免与视频编码混淆，此处省略具体实现。
@Suppress("unused")
private fun audioNotes() {
    // 1) AudioRecord(AudioSource.MIC, sampleRate, CHANNEL_IN_STEREO, ENCODING_PCM_16BIT)
    // 2) MediaCodec(MIMETYPE_AUDIO_AAC)，输入为 ByteBuffer，逐块 feed + drain 取 AAC 帧
    // 3) 音视频分别得到 trackIndex，交 MediaMuxer 写入同一 MP4，用 presentationTimeUs 同步
}
