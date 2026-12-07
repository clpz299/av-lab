package com.avlab.player

import android.os.Bundle
import androidx.appcompat.app.AppCompatActivity
import androidx.media3.common.MediaItem
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.ui.PlayerView

/**
 * L2-12 Android 播放器 SDK 集成 —— 最小可运行骨架。
 *
 * 生命周期与播放器一一对应：
 *   onCreate  创建 ExoPlayer，绑定 PlayerView，设置媒体并 prepare
 *   onStart   继续播放
 *   onStop    暂停（释放音频焦点/摄像头，省电）
 *   onDestroy 释放播放器，避免泄漏
 */
class MainActivity : AppCompatActivity() {

    private lateinit var player: ExoPlayer
    private lateinit var view: PlayerView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        view = findViewById(R.id.player_view)

        // 1) 创建播放内核（此处 = Media3/ExoPlayer；换 IJK/FFmpeg 见 README）
        player = ExoPlayer.Builder(this).build()
        view.player = player

        // 2) 设置媒体源并准备：支持本地文件、HTTP/HLS/RTMP(需扩展 datasource)
        val url = "https://example.com/sample.mp4"
        player.setMediaItem(MediaItem.fromUri(url))
        player.prepare()
        player.playWhenReady = true
    }

    override fun onStart() {
        super.onStart()
        player.play()
    }

    override fun onStop() {
        super.onStop()
        player.pause()
    }

    override fun onDestroy() {
        super.onDestroy()
        player.release()
    }
}
