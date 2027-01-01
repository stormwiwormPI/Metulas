package com.stormwiwormpi.metulas;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.net.Uri;

/** The first thing Android starts in the process of a game that runs inside Metulas (see GameHost). It holds no data. */
public class HostStart extends ContentProvider {
    @Override public boolean onCreate() { GameHost.enter(getContext()); return true; }
    @Override public Cursor query(Uri u, String[] p, String s, String[] a, String o) { return null; }
    @Override public String getType(Uri u) { return null; }
    @Override public Uri insert(Uri u, ContentValues v) { return null; }
    @Override public int delete(Uri u, String s, String[] a) { return 0; }
    @Override public int update(Uri u, ContentValues v, String s, String[] a) { return 0; }
}
