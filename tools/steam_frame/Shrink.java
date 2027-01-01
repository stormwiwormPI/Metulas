import java.awt.*; import java.awt.image.*; import java.io.*; import javax.imageio.*; import javax.imageio.stream.*;
/** Shrink <in> <out.jpg> <max width>: background pictures small enough for a headset. */
public class Shrink { public static void main(String[] a) throws Exception { BufferedImage i = ImageIO.read(new File(a[0])); int w = Math.min(i.getWidth(), Integer.parseInt(a[2])), h = (int) ((long) i.getHeight() * w / i.getWidth());
  BufferedImage o = new BufferedImage(w, h, BufferedImage.TYPE_INT_RGB); Graphics2D g = o.createGraphics(); g.setRenderingHint(RenderingHints.KEY_INTERPOLATION, RenderingHints.VALUE_INTERPOLATION_BICUBIC);
  if (i.getWidth() > w) g.drawImage(i.getScaledInstance(w, h, Image.SCALE_AREA_AVERAGING), 0, 0, null); else g.drawImage(i, 0, 0, null);
  ImageWriter r = ImageIO.getImageWritersByFormatName("jpg").next(); ImageWriteParam p = r.getDefaultWriteParam(); p.setCompressionMode(ImageWriteParam.MODE_EXPLICIT); p.setCompressionQuality(.92f);
  try (ImageOutputStream s = ImageIO.createImageOutputStream(new File(a[1]))) { r.setOutput(s); r.write(null, new IIOImage(o, null, null), p); } } }
