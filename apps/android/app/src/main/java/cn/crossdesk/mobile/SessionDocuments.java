package cn.crossdesk.mobile;

import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.webkit.MimeTypeMap;
import java.io.*;
import java.nio.file.Files;
import java.nio.charset.StandardCharsets;
import java.util.Locale;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** Private session files; document-provider reads/writes never run on UI/RTC threads. */
final class SessionDocuments {
    interface Prepared { void ready(File file,String name); void failed(); }
    private final Context context;
    private final ExecutorService io=Executors.newSingleThreadExecutor(r->new Thread(r,"CrossDesk documents"));
    final File directory;
    private volatile boolean closed;
    SessionDocuments(Context context){
        this.context=context.getApplicationContext();
        directory=new File(context.getCacheDir(),"transfers/"+UUID.randomUUID());
    }
    void prepare(Uri uri,Prepared callback){
        io.execute(()->{
            File staged=null;
            try{
                if(closed)return;
                String name="file";
                try(Cursor cursor=context.getContentResolver().query(uri,new String[]{OpenableColumns.DISPLAY_NAME},null,null,null)){
                    if(cursor!=null&&cursor.moveToFirst())name=cursor.getString(0);
                }
                name=safeName(name);
                Files.createDirectories(directory.toPath());
                staged=File.createTempFile("sending-",".part",directory);
                try(InputStream input=context.getContentResolver().openInputStream(uri);OutputStream output=new FileOutputStream(staged)){
                    if(input==null)throw new IOException("No input");
                    copy(input,output);
                }
                if(closed){Files.deleteIfExists(staged.toPath());return;}
                name=ensureOriginalExtension(uri,staged,name);
                callback.ready(staged,name);
            }catch(Exception error){
                if(staged!=null)staged.delete();
                if(!closed)callback.failed();
            }
        });
    }
    private String ensureOriginalExtension(Uri uri,File staged,String name){
        int dot=name.lastIndexOf('.');
        if(dot>0&&dot<name.length()-1)return name;
        String ext=extensionFromMime(context.getContentResolver().getType(uri));
        if(ext==null||ext.isEmpty())ext=detectExtensionFromHeader(staged);
        if(ext==null||ext.isEmpty())return name;
        String base="file".equals(name)?"media_"+System.currentTimeMillis():name;
        return base+"."+ext;
    }
    private static String extensionFromMime(String mime){
        if(mime==null)return null;
        String lower=mime.trim().toLowerCase(Locale.ROOT);
        if(lower.isEmpty()||"*/*".equals(lower)||"application/octet-stream".equals(lower))return null;
        switch(lower){
            case "image/jpeg":
            case "image/jpg":return "jpg";
            case "image/png":return "png";
            case "image/webp":return "webp";
            case "image/gif":return "gif";
            case "image/heic":return "heic";
            case "image/heif":return "heif";
            case "image/bmp":
            case "image/x-ms-bmp":return "bmp";
            case "video/mp4":return "mp4";
            case "video/quicktime":return "mov";
            case "application/pdf":return "pdf";
            default:break;
        }
        String ext=MimeTypeMap.getSingleton().getExtensionFromMimeType(lower);
        return (ext!=null&&!ext.isEmpty()&&!"bin".equalsIgnoreCase(ext))?ext.toLowerCase(Locale.ROOT):null;
    }
    private static String detectExtensionFromHeader(File file){
        byte[] h=new byte[16];
        int n;
        try(InputStream in=new FileInputStream(file)){
            n=in.read(h);
        }catch(Exception ignored){return null;}
        if(n<4)return null;
        if((h[0]&0xFF)==0x89&&h[1]==0x50&&h[2]==0x4E&&h[3]==0x47)return "png";
        if((h[0]&0xFF)==0xFF&&(h[1]&0xFF)==0xD8&&(h[2]&0xFF)==0xFF)return "jpg";
        if(h[0]=='G'&&h[1]=='I'&&h[2]=='F'&&h[3]=='8')return "gif";
        if(n>=12&&h[0]=='R'&&h[1]=='I'&&h[2]=='F'&&h[3]=='F'&&h[8]=='W'&&h[9]=='E'&&h[10]=='B'&&h[11]=='P')return "webp";
        if(h[0]=='B'&&h[1]=='M')return "bmp";
        if(h[0]=='%'&&h[1]=='P'&&h[2]=='D'&&h[3]=='F')return "pdf";
        if(n>=12&&h[4]=='f'&&h[5]=='t'&&h[6]=='y'&&h[7]=='p'){
            String brand=new String(h,8,4,StandardCharsets.US_ASCII);
            if("heic".equals(brand)||"heix".equals(brand)||"mif1".equals(brand))return "heic";
            if("heif".equals(brand)||"msf1".equals(brand))return "heif";
            return "mp4";
        }
        if(h[0]==0x50&&h[1]==0x4B&&h[2]==0x03&&h[3]==0x04)return "zip";
        return null;
    }
    void save(File file,Uri uri,java.util.function.Consumer<Boolean> completion){
        io.execute(()->{
            boolean success=false;
            try{
                if(closed)return;
                try(InputStream input=new FileInputStream(file);OutputStream output=context.getContentResolver().openOutputStream(uri,"wt")){
                    if(output==null)throw new IOException("No output");
                    copy(input,output);
                }
                success=true;
            }catch(Exception ignored){ }
            if(!closed)completion.accept(success);
        });
    }
    private void copy(InputStream input,OutputStream output)throws IOException{
        byte[] bytes=new byte[64*1024];int count;
        while((count=input.read(bytes))!=-1){if(closed)throw new IOException("Session closed");output.write(bytes,0,count);}
    }
    static String safeName(String value){
        if(value==null)return "file";
        value=value.replace('\\','/');value=value.substring(value.lastIndexOf('/')+1).replaceAll("[\\p{Cntrl}:]","_");
        return value.isEmpty()||value.equals(".")||value.equals("..")||value.getBytes(StandardCharsets.UTF_8).length>240?"file":value;
    }
    // Called after native file handles have closed. Queue cleanup behind any provider I/O.
    void close(){closed=true;io.execute(()->remove(directory));io.shutdown();}
    private static void remove(File file){File[] children=file.listFiles();if(children!=null)for(File child:children)remove(child);file.delete();}
}
