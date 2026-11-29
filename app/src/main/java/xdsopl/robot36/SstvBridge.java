/*
Pocket Spectra: public entry point to the Robot36 SSTV decoder (whose classes are package-private).
The decoder itself is Copyright 2024 Ahmet Inan <xdsopl@gmail.com>, 0BSD licence (LICENSE-robot36.txt).
*/

package xdsopl.robot36;

public class SstvBridge {
	private final PixelBuffer scope;
	private final PixelBuffer image;
	private final Decoder decoder;

	public SstvBridge(int sampleRate) {
		scope = new PixelBuffer(640, 2 * 1280);
		image = new PixelBuffer(800, 616);
		decoder = new Decoder(scope, image, "Raw", sampleRate);
		decoder.setMode("Auto");  // unknown name = automatic mode detection (VIS code)
	}

	/** Feeds mono audio (overwritten!). Returns true when new image lines are available. */
	public boolean process(float[] mono) {
		return decoder.process(mono, 0);
	}

	public String modeName() { return decoder.currentMode.getName(); }

	/** Line currently being written, -1 when no picture is in progress. */
	public int line() { return image.line; }

	public int width() { return image.width; }

	public int height() { return image.height; }

	/** True once the picture is complete; call reset() after taking it. */
	public boolean complete() { return image.line >= image.height && image.height > 0; }

	public int[] pixels() { return image.pixels; }

	public void reset() { image.line = -1; }
}
